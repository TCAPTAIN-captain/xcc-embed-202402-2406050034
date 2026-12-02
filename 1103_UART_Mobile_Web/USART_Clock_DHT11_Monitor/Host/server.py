#!/usr/bin/env python3
"""串口上报与手机网页监测上位机.

职责：
  1. 后台独占 COM 口，按行解析 BOOT / ENV / ERR / ACK / TIME 文本消息；
  2. 保存最新有效样本和接收时间，历史最多 180 条，超过 7 秒标记过期；
  3. 提供 HTTP 服务：GET / 、GET /api/data 、POST /api/sync；
  4. POST /api/sync 仅返回 202 排队，随后用 0xFF 探测恢复 7 字节组包边界，
     再发送电脑本地日期时间，只有收到 TIME,OK 才认定校时成功（3 秒截止）；
  5. --follow-pc-time 每秒把电脑时间下发到开发板，使 LCD/数码管实时跟随电脑。

用法：
  py -m pip install -r requirements.txt
  py server.py --list
  py server.py --port COM5 --http 8765
  py server.py --port COM5 --http 8765 --follow-pc-time   # 板载时钟实时跟随电脑
  py server.py --self-test       # 无硬件时的协议自测
"""
import argparse
import datetime as dt
import json
import math
import os
import queue
import re
import socket
import sys
import threading
import time
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

STALE_SECONDS = 7.0
HISTORY_MAX = 180
SYNC_TIMEOUT = 3.0
BAUDRATE = 115200
DEFAULT_HTTP = 8765

RE_ENV = re.compile(r'^ENV,(\d+),(\d+\.\d),(\d+\.\d),(OK)$')
RE_ERR = re.compile(r'^ERR,DHT11,(\d+)$')
RE_ACK = re.compile(r'^ACK,(\d+)$')
RE_TIME = re.compile(r'^TIME,(OK|INVALID)$')


def iso_now():
    return dt.datetime.now().astimezone().isoformat(timespec='seconds')


def make_packet(now=None):
    """课件七字节日期包：年-2000, 月, 日, 星期(1=周一), 时, 分, 秒."""
    now = now or dt.datetime.now()
    if not 2000 <= now.year <= 2099:
        raise ValueError('协议仅支持 2000-2099 年')
    return bytes((now.year - 2000, now.month, now.day,
                  now.isoweekday(), now.hour, now.minute, now.second))


def packet_hex(packet):
    return ' '.join('%02X' % b for b in packet)


class MonitorState(object):
    def __init__(self, port=None):
        self.port = port
        self.lock = threading.RLock()
        self.ser = None
        self.ser_lock = threading.RLock()
        self.connected = False
        self.connect_error = None
        self.history = deque(maxlen=HISTORY_MAX)
        self.last_valid = None
        self.last_seq = None
        self.boot_count = 0
        self.sensor_status = 'unknown'
        self.sensor_code = None
        self.sensor_at = None
        self.error_code = None
        self.error_at = None
        self.last_ack = None
        self.ack_count = 0
        self.time_events = queue.Queue()
        self.sync = {
            'state': 'idle', 'message': '尚未发起校时',
            'started_at': None, 'finished_at': None,
            'probe': None, 'packet': None, 'sent_at': None,
        }
        self.sync_busy = False
        self.follow = {
            'enabled': False, 'last_sent': None,
            'count': 0, 'last_error': None,
        }

    # ---------- serial helpers ----------
    def set_connected(self, value, error=None):
        with self.lock:
            self.connected = bool(value)
            self.connect_error = error
            if not value:
                self.sensor_status = 'disconnected'
                self.sensor_at = iso_now()

    def write_bytes(self, data):
        with self.ser_lock:
            ser = self.ser
            if ser is None or not self.connected:
                return False
            try:
                ser.write(data)
                ser.flush()
                return True
            except Exception as exc:                    # noqa: BLE001
                self.set_connected(False, str(exc))
                return False

    def clear_input_buffer(self):
        with self.ser_lock:
            ser = self.ser
            if ser is None:
                return
            try:
                ser.reset_input_buffer()
            except Exception:                           # noqa: BLE001
                pass

    def drain_time_events(self):
        while True:
            try:
                self.time_events.get_nowait()
            except queue.Empty:
                break

    # ---------- line parser ----------
    def parse_line(self, raw):
        line = raw.strip()
        if not line:
            return ('empty', None)

        if line.startswith('BOOT,'):
            with self.lock:
                self.boot_count += 1
                self.last_seq = None
                self.sensor_status = 'unknown'
                self.sensor_code = None
                self.sensor_at = iso_now()
                # 开机信息清除旧校时提示，但不删除已有历史样本。
                self.sync = {
                    'state': 'idle', 'message': '收到开机信息，已清除旧校时提示',
                    'started_at': None, 'finished_at': None,
                    'probe': None, 'packet': None, 'sent_at': None,
                }
            return ('boot', line)

        m = RE_ACK.match(line)
        if m:
            n = int(m.group(1))
            with self.lock:
                self.last_ack = n
                self.ack_count = n
            return ('ack', n)

        m = RE_ENV.match(line)
        if m:
            seq = int(m.group(1))
            temp = float(m.group(2))
            humi = float(m.group(3))
            if not (0.0 <= temp <= 60.0 and 0.0 <= humi <= 100.0):
                return ('invalid', line)
            now = dt.datetime.now().astimezone()
            sample = {
                'seq': seq,
                'temp': temp,
                'humi': humi,
                'received_at': now.isoformat(timespec='seconds'),
                'received_ts': time.time(),
            }
            with self.lock:
                if self.last_seq is not None and seq < self.last_seq:
                    self.sync = {
                        'state': 'idle', 'message': '序号回退，已清除旧校时提示',
                        'started_at': None, 'finished_at': None,
                        'probe': None, 'packet': None, 'sent_at': None,
                    }
                self.last_seq = seq
                self.last_valid = dict(sample)
                self.history.append(dict(sample))
                self.sensor_status = 'ok'
                self.sensor_code = None
                self.sensor_at = sample['received_at']
                self.error_code = None
            return ('env', self._public_sample(sample))

        m = RE_ERR.match(line)
        if m:
            code = int(m.group(1))
            with self.lock:
                # 失败保留上次有效读数，只改变状态标记。
                self.sensor_status = 'error'
                self.sensor_code = code
                self.sensor_at = iso_now()
                self.error_code = code
                self.error_at = self.sensor_at
            return ('err', code)

        m = RE_TIME.match(line)
        if m:
            result = m.group(1)
            self.time_events.put(result)
            return ('time', result)

        return ('unknown', line)

    @staticmethod
    def _public_sample(sample):
        if sample is None:
            return None
        return {k: v for k, v in sample.items() if k != 'received_ts'}

    # ---------- web snapshot ----------
    def snapshot(self):
        with self.lock:
            now_ts = time.time()
            last = self.last_valid
            age = None
            stale = True
            if last is not None:
                age = max(0.0, now_ts - float(last['received_ts']))
                stale = (age > STALE_SECONDS) or (not self.connected)
            status = self.sensor_status
            if not self.connected:
                status = 'disconnected'
            return {
                'server_time': iso_now(),
                'port': self.port,
                'connected': self.connected,
                'connect_error': self.connect_error,
                'sensor_status': status,
                'sensor_code': self.sensor_code,
                'sensor_at': self.sensor_at,
                'error_code': self.error_code,
                'error_at': self.error_at,
                'stale': stale,
                'age_seconds': None if age is None else round(age, 1),
                'last_sample': self._public_sample(last),
                'history': [self._public_sample(s) for s in self.history],
                'last_ack': self.last_ack,
                'ack_count': self.ack_count,
                'boot_count': self.boot_count,
                'sync': dict(self.sync),
                'follow': dict(self.follow),
                'limits': {
                    'stale_seconds': STALE_SECONDS,
                    'history_max': HISTORY_MAX,
                    'sync_timeout': SYNC_TIMEOUT,
                    'baudrate': BAUDRATE,
                },
                'time_source': ('电脑每秒下发，开发板实时跟随' if self.follow['enabled']
                                else '电脑接收时间（开发板无 RTC，断电不保持）'),
            }


def list_ports():
    try:
        from serial.tools import list_ports as lp
    except ImportError:
        print('请先安装: py -m pip install -r requirements.txt', file=sys.stderr)
        return 2
    ports = list(lp.comports())
    if not ports:
        print('未发现串口。')
    for p in ports:
        print('%s  %s' % (p.device, p.description))
    return 0


def serial_reader(state):
    """独占串口；USB 拔出后每 1 秒尝试重连，不伪造有效数据。"""
    try:
        import serial                                   # lazy: --self-test 无需安装
    except Exception as exc:                            # noqa: BLE001
        state.set_connected(False,
                            'pyserial 导入失败：%s；请运行 py -3 -m pip install -r requirements.txt' % exc)
        return

    linebuf = bytearray()
    while True:
        if not state.connected:
            try:
                with state.ser_lock:
                    state.ser = serial.Serial(state.port, BAUDRATE, timeout=0.2,
                                              write_timeout=2)
                state.set_connected(True)
                linebuf = bytearray()
                print('串口已连接: %s' % state.port)
            except Exception as exc:                    # noqa: BLE001
                state.set_connected(False, str(exc))
                time.sleep(1.0)
                continue

        try:
            with state.ser_lock:
                data = state.ser.read(256)
            if data:
                for b in data:
                    if b == 0x0A:                       # LF
                        text = linebuf.decode('utf-8', 'replace')
                        linebuf = bytearray()
                        state.parse_line(text)
                    elif b == 0x0D:                     # CR ignored
                        pass
                    else:
                        linebuf.append(b)
                        if len(linebuf) > 256:
                            linebuf = bytearray()       # runaway line guard
            else:
                time.sleep(0.01)
        except Exception as exc:                        # noqa: BLE001
            with state.ser_lock:
                try:
                    state.ser.close()
                except Exception:                       # noqa: BLE001
                    pass
                state.ser = None
            state.set_connected(False, str(exc))
            print('串口断开: %s' % exc)
            time.sleep(1.0)


def run_sync_transaction(state, timeout=SYNC_TIMEOUT):
    """0xFF 探测边界 -> 7 字节电脑时间 -> 只认实际日期包的 TIME,OK。"""
    started = time.monotonic()
    deadline = started + timeout
    result = {
        'state': 'failed', 'message': '', 'probe': None,
        'packet': None, 'sent_at': None,
    }

    if not state.connected:
        result['message'] = '串口未连接，无法校时'
        return result

    state.drain_time_events()
    state.clear_input_buffer()

    probe_ok = False
    for i in range(1, 8):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            result['message'] = '3 秒内未完成 0xFF 边界探测'
            return result
        if not state.write_bytes(b'\xff'):
            result['message'] = '探测时串口断开'
            return result
        try:
            event = state.time_events.get(timeout=min(0.15, remaining))
        except queue.Empty:
            continue
        if event in ('OK', 'INVALID'):
            # 0xFF 包必然非法；收到 TIME,INVALID 说明一组 7 字节刚结束，
            # 逐字节等待时此刻 pos 已归零，组包边界恢复。
            probe_ok = True
            result['probe'] = {'bytes': i, 'result': event}
            break

    if not probe_ok:
        result['message'] = '0xFF 探测未收到 TIME,INVALID，边界未恢复'
        return result

    state.drain_time_events()
    now = dt.datetime.now().astimezone()
    try:
        packet = make_packet(now)
    except ValueError as exc:
        result['message'] = str(exc)
        return result

    result['packet'] = packet_hex(packet)
    result['sent_at'] = now.isoformat(timespec='seconds')
    if not state.write_bytes(packet):
        result['message'] = '发送日期包时串口断开'
        return result

    remaining = deadline - time.monotonic()
    if remaining <= 0:
        result['message'] = '3 秒内未收到 TIME 确认'
        return result
    try:
        event = state.time_events.get(timeout=remaining)
    except queue.Empty:
        result['message'] = '3 秒内未收到 TIME 确认'
        return result

    if event == 'OK':
        result['state'] = 'success'
        result['message'] = '开发板已确认 TIME,OK，校时成功'
    else:
        result['message'] = '开发板拒绝日期包（TIME,INVALID），原时钟未改变'
    return result


def sync_worker(state, jobs):
    while True:
        jobs.get()
        with state.lock:
            state.sync_busy = True
            state.sync.update({
                'state': 'running', 'message': '正在用 0xFF 恢复组包边界…',
                'started_at': iso_now(), 'finished_at': None,
                'probe': None, 'packet': None, 'sent_at': None,
            })
        try:
            result = run_sync_transaction(state)
        except Exception as exc:                        # noqa: BLE001
            result = {
                'state': 'failed', 'message': '校时异常：%s' % exc,
                'probe': None, 'packet': None, 'sent_at': None,
            }
        finally:
            with state.lock:
                state.sync.update(result)
                state.sync['finished_at'] = iso_now()
                state.sync_busy = False
        jobs.task_done()


def time_follower(state):
    """每秒把电脑当前时间写入开发板，使 LCD/数码管实时跟随电脑。

    手动校时事务期间暂停；TIME,OK/INVALID 由事务消费，这里直接丢弃周期
    确认，避免无界堆积。7 字节下行格式不变，因此固件无需改动。
    """
    while True:
        # 对齐到整点后 30 ms 再发，板子显示秒与电脑秒基本同步。
        target = math.floor(time.time()) + 1.0 + 0.03
        time.sleep(max(0.02, target - time.time()))

        with state.lock:
            if not state.connected:
                continue
            if state.sync_busy or state.sync['state'] in ('queued', 'running'):
                continue

        try:
            now = dt.datetime.now().astimezone()
            packet = make_packet(now)
        except ValueError as exc:                       # noqa: BLE001
            with state.lock:
                state.follow['last_error'] = str(exc)
            continue

        if state.write_bytes(packet):
            state.drain_time_events()                   # 周期确认不需要展示
            with state.lock:
                state.follow['last_sent'] = now.isoformat(timespec='seconds')
                state.follow['count'] += 1
                state.follow['last_error'] = None
        else:
            with state.lock:
                state.follow['last_error'] = '串口写入失败，等待重连'


class DemoSerial(object):
    """仅供无硬件预览：模拟文本上行和 TIME 确认，不是真实采集。"""

    def __init__(self, owner):
        self.owner = owner
        self.writes = []

    def write(self, data):
        self.writes.append(bytes(data))
        for _ in data:
            self.owner.parse_line('ACK,%d' % (self.owner.ack_count + 1))
        if data == b'\xff':
            self.owner.parse_line('TIME,INVALID')
        elif len(data) == 7:
            self.owner.parse_line('TIME,OK')
        return len(data)

    def flush(self):
        pass

    def reset_input_buffer(self):
        pass

    def close(self):
        pass


def demo_feeder(state, fail_at=0, stop_after=0):
    seq = 0
    while True:
        time.sleep(2.0)
        seq += 1
        if fail_at and seq == fail_at:
            state.parse_line('ERR,DHT11,3')
            continue
        if stop_after and seq > stop_after:
            continue                                    # 让数据自然过期
        temp = 20.0 + 3.0 * math.sin(seq / 5.0)
        humi = 50.0 + 8.0 * math.sin(seq / 7.0)
        state.parse_line('ENV,%d,%.1f,%.1f,OK' % (seq, temp, humi))


def self_test():
    """无硬件验证：解析、缓存上限、过期判定、0xFF 探测与 TIME 确认。"""
    st = MonitorState('SELFTEST')
    st.set_connected(True)

    st.parse_line('BOOT,test,V2')
    assert st.boot_count == 1 and st.sync['state'] == 'idle'
    st.parse_line('ACK,1')
    st.parse_line('ACK,2')
    assert st.last_ack == 2
    st.parse_line('ENV,1,14.2,58.0,OK')
    assert st.snapshot()['last_sample']['temp'] == 14.2
    st.parse_line('ERR,DHT11,3')
    assert st.snapshot()['sensor_status'] == 'error'
    assert st.snapshot()['last_sample']['temp'] == 14.2   # 失败保留旧值
    st.parse_line('TIME,INVALID')
    assert st.time_events.get_nowait() == 'INVALID'

    for i in range(200):
        st.parse_line('ENV,%d,20.0,50.0,OK' % (i + 2))
    assert len(st.history) == HISTORY_MAX
    assert st.snapshot()['history'][0]['seq'] == 22

    st.last_valid['received_ts'] -= (STALE_SECONDS + 1.0)
    assert st.snapshot()['stale'] is True
    st.last_valid['received_ts'] = time.time()
    assert st.snapshot()['stale'] is False

    class FakeSerial(object):
        def __init__(self, owner):
            self.owner = owner
            self.writes = []

        def write(self, data):
            self.writes.append(data)
            for _ in data:
                self.owner.parse_line('ACK,%d' % (self.owner.ack_count + 1))
            if data == b'\xff':
                self.owner.parse_line('TIME,INVALID')
            elif len(data) == 7:
                self.owner.parse_line('TIME,OK')
            return len(data)

        def flush(self):
            pass

        def reset_input_buffer(self):
            pass

        def close(self):
            pass

    st.ser = FakeSerial(st)
    st.set_connected(True)
    result = run_sync_transaction(st)
    assert result['state'] == 'success', result
    assert result['probe']['bytes'] == 1
    assert result['packet']
    assert len(st.ser.writes[-1]) == 7

    # 遍历所有可能的错位起点：第 n 个探测字节才完成一组时也必须恢复边界
    for threshold in range(1, 8):
        st2 = MonitorState('MISALIGN%d' % threshold)
        st2.set_connected(True)

        class FakeMisaligned(object):
            def __init__(self, owner, at):
                self.owner = owner
                self.at = at
                self.count = 0
                self.writes = []

            def write(self, data):
                self.writes.append(data)
                for _ in data:
                    self.count += 1
                    self.owner.parse_line('ACK,%d' % self.count)
                if data == b'\xff' and self.count == self.at:
                    self.owner.parse_line('TIME,INVALID')
                elif len(data) == 7:
                    self.owner.parse_line('TIME,OK')
                return len(data)

            def flush(self):
                pass

            def reset_input_buffer(self):
                pass

            def close(self):
                pass

        st2.ser = FakeMisaligned(st2, threshold)
        r2 = run_sync_transaction(st2)
        assert r2['state'] == 'success', (threshold, r2)
        assert r2['probe']['bytes'] == threshold, (threshold, r2)

    # 序号回退清除旧校时提示
    st.sync = {'state': 'success', 'message': 'old'}
    st.parse_line('ENV,1,21.0,51.0,OK')
    assert st.sync['state'] == 'idle'

    print('SELFTEST OK: 解析/180样本/7秒过期/0xFF探测(1~7错位)/TIME确认/序号回退 全部通过')
    print('模拟校时:', json.dumps(result, ensure_ascii=False))
    return 0


def make_handler(state, html):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def log_message(self, fmt, *args):
            sys.stderr.write('[HTTP] ' + (fmt % args) + '\n')

        def _send(self, code, body, content_type):
            data = body.encode('utf-8') if isinstance(body, str) else body
            self.send_response(code)
            self.send_header('Content-Type', content_type)
            self.send_header('Content-Length', str(len(data)))
            self.send_header('Cache-Control', 'no-store')
            self.send_header('Access-Control-Allow-Origin', '*')
            self.end_headers()
            self.wfile.write(data)

        def _json(self, code, obj):
            self._send(code, json.dumps(obj, ensure_ascii=False),
                       'application/json; charset=utf-8')

        def do_GET(self):
            path = self.path.split('?', 1)[0]
            if path in ('/', '/index.html'):
                self._send(200, html, 'text/html; charset=utf-8')
            elif path == '/api/data':
                self._json(200, state.snapshot())
            elif path == '/api/health':
                self._json(200, {'ok': True, 'connected': state.connected})
            else:
                self._json(404, {'error': 'not found'})

        def do_POST(self):
            path = self.path.split('?', 1)[0]
            if path != '/api/sync':
                self._json(404, {'error': 'not found'})
                return
            if not SYNC_JOBS.full():
                with state.lock:
                    state.sync_busy = True
                    state.sync.update({
                        'state': 'queued', 'message': '校时任务已排队，等待开发板确认',
                        'started_at': None, 'finished_at': None,
                        'probe': None, 'packet': None, 'sent_at': None,
                    })
                SYNC_JOBS.put(1)
                self._json(202, {
                    'status': 'queued',
                    'note': 'HTTP 202 只表示排队，不等于校时成功',
                    'sync': state.snapshot()['sync'],
                })
            else:
                self._json(409, {
                    'status': 'busy',
                    'note': '已有校时任务在执行，请等待本次事务结束',
                    'sync': state.snapshot()['sync'],
                })

    return Handler


SYNC_JOBS = queue.Queue(maxsize=1)


def local_ips():
    ips = set()
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(('8.8.8.8', 80))
        ips.add(s.getsockname()[0])
        s.close()
    except Exception:                                   # noqa: BLE001
        pass
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None,
                                       socket.AF_INET):
            ips.add(info[4][0])
    except Exception:                                   # noqa: BLE001
        pass
    return sorted(ip for ip in ips if not ip.startswith('127.'))


def main(argv=None):
    parser = argparse.ArgumentParser(description='串口上报与手机网页监测上位机')
    parser.add_argument('--port', help='串口名，例如 COM5')
    parser.add_argument('--list', action='store_true', help='列出可用串口')
    parser.add_argument('--http', type=int, default=DEFAULT_HTTP, help='HTTP 端口，默认 8765')
    parser.add_argument('--bind', default='0.0.0.0', help='监听地址，默认 0.0.0.0')
    parser.add_argument('--self-test', action='store_true', help='无硬件协议自测')
    parser.add_argument('--demo', action='store_true', help='无硬件演示模式（模拟数据，不是真实采集）')
    parser.add_argument('--demo-fail-at', type=int, default=0, help='演示：第 N 次采样注入 ERR,DHT11,3')
    parser.add_argument('--demo-stop-after', type=int, default=0, help='演示：第 N 次后停止新样本，用于观察过期')
    parser.add_argument('--follow-pc-time', action='store_true',
                        help='每秒下发电脑时间，让开发板 LCD/数码管实时跟随')
    args = parser.parse_args(argv)

    if args.self_test:
        return self_test()
    if args.list:
        return list_ports()
    if not args.port and not args.demo:
        parser.error('请用 --port 指定串口，或先执行 --list，或使用 --demo')

    if args.port:
        try:
            from serial.tools import list_ports as lp
            available = [p.device for p in lp.comports()]
            if args.port.upper() not in [p.upper() for p in available]:
                print('警告：指定串口 %s 不在当前可用列表中：%s' %
                      (args.port, ', '.join(available) if available else '无'),
                      file=sys.stderr)
                print('请运行 py -3 server.py --list 后使用列表中的实际端口名。',
                      file=sys.stderr)
        except Exception:                               # noqa: BLE001
            pass                                        # 由 serial_reader 给出具体错误

    web_file = Path(__file__).resolve().parent / 'web' / 'index.html'
    try:
        html = web_file.read_text(encoding='utf-8')
    except OSError:
        html = '<!doctype html><meta charset="utf-8"><title>页面缺失</title><p>web/index.html not found</p>'

    if args.demo:
        state = MonitorState('DEMO-模拟数据')
        state.ser = DemoSerial(state)
        state.set_connected(True)
        state.parse_line('BOOT,DEMO,V2')
        state.parse_line('ENV,1,20.0,50.0,OK')
        threading.Thread(target=demo_feeder,
                         args=(state, args.demo_fail_at, args.demo_stop_after),
                         daemon=True).start()
        print('演示模式已启动：数据为软件模拟，不是真实硬件采集。')
    else:
        state = MonitorState(args.port)
        reader = threading.Thread(target=serial_reader, args=(state,), daemon=True)
        reader.start()
    worker = threading.Thread(target=sync_worker, args=(state, SYNC_JOBS), daemon=True)
    worker.start()
    if args.follow_pc_time:
        with state.lock:
            state.follow['enabled'] = True
        follower = threading.Thread(target=time_follower, args=(state,), daemon=True)
        follower.start()

    server = ThreadingHTTPServer((args.bind, args.http), make_handler(state, html))
    print('上位机已启动: 串口 %s @ %d, HTTP %s:%d' %
          (state.port, BAUDRATE, args.bind, args.http))
    if args.follow_pc_time:
        print('电脑时间实时跟随：已开启（每秒下发 7 字节时间包）')
    print('本机访问: http://127.0.0.1:%d/' % args.http)
    for ip in local_ips():
        print('手机访问: http://%s:%d/  （电脑与手机需同一局域网/热点）' %
              (ip, args.http))
    print('按 Ctrl+C 停止')
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
        with state.ser_lock:
            if state.ser is not None:
                try:
                    state.ser.close()
                except Exception:                       # noqa: BLE001
                    pass
    return 0


if __name__ == '__main__':
    sys.exit(main())

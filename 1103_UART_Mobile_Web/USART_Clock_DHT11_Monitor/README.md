# 串口上报与手机网页监测（STM32F407ZET6）

在已有本地显示工程基础上增加第二阶段：**开发板通过 USART1 把真实采集数据上报电脑，电脑缓存并提供 HTTP 服务，手机浏览器查看；网页点击校时后，电脑用本地时间经串口下发，开发板确认后才算成功。**

- 固件版本：**V2**（文本上行协议，必须重新烧录本目录 HEX；V1 的二进制 ACK 不再适用）
- 硬件：星火 STM32F407ZET6 开发板、LCD、板载 DHT11、数据 USB 线、Windows 11 电脑与手机
- 工具：CubeMX + Keil MDK（ARM Compiler 6、MicroLIB、STM32F4 设备包）；Python 3.9+ + pyserial

## 1. 目录结构

```
USART_Clock_DHT11_Monitor/
├─ USART_Clock_DHT11_Monitor.ioc   CubeMX 配置
├─ Core/Inc, Core/Src              应用源码（main/clock/uart_protocol/lcd/seg/dht11/tim/fsmc/gpio/usart）
├─ Drivers/                        HAL 驱动 + CMSIS
├─ MDK-ARM/
│  ├─ USART_Clock_DHT11_Monitor.uvprojx   Keil 工程（AC6 + MicroLIB）
│  └─ USART_Clock_DHT11_Monitor/
│     ├─ firmware.hex                ← V2 固件，可直接烧录
│     ├─ firmware.axf / firmware.bin
├─ build/                          AC6 命令行构建产物
├─ build_ac6.sh                    可选：一键命令行编译
├─ Host/
│  ├─ server.py                    上位机：串口解析 + 缓存 + HTTP 服务 + 校时事务
│  ├─ requirements.txt             pyserial 依赖
│  └─ web/index.html               深色科技风手机页面
└─ Tools/
   ├─ pc_set_time.py               第一阶段遗留脚本（二进制 ACK，V2 不再使用）
   └─ cmsis-dap.cfg                OpenOCD 配置备用
```

## 2. 硬件连接与既有功能

| 功能 | 引脚 / 接口 | 说明 |
| --- | --- | --- |
| USART1 | PA9(TX) / PA10(RX) | 115200、8N1、无流控；板载 USB 串口桥 |
| SWD 下载 | PA13 / PA14 | CMSIS-DAP，与串口共用同一根 USB 线但功能独立 |
| 软件时钟 | TIM6 | 84 MHz / 8400 / 10000 = 1 Hz，无 RTC，复位恢复初值 |
| 数码管扫描 | TIM7 | 84 MHz / 84 / 500 = 2 kHz，逐位扫描 6 位共阳数码管 |
| 数码管 | FSMC NE3 (0x68000000) | D[7:0] 段码，D[13:8] 位选，两片 74HC573 |
| LCD | FSMC NE4 | ILI9341 320×240 横屏，A6(PF12) 作 RS |
| DHT11 | PC13 | 开漏 + 外部上拉，DWT 边沿捕获，≥2 s 采样间隔 |
| 按键 | PE0 / PE1 / PE2 | 调时 / 分 / 秒，低电平有效 |
| LED L1~L8 | PF0~PF7 | 低电平点亮；本工程保持输出高电平，常灭 |

本地显示行为保持不变：白底标题 + 绿色大时间 + 日期星期；蓝底温湿度与 `DHT11: OK/ERROR`；数码管 `HH.MM.SS`。LCD 按字段变化重写，不整屏闪烁；NE3 锁存保持 `DATAST=160`。

## 3. 快速开始

### 3.1 烧录固件

1. USB 线连接开发板（CMSIS-DAP + 串口桥）。
2. 烧录 `MDK-ARM/USART_Clock_DHT11_Monitor/firmware.hex`（Keil Load 或其他烧录工具）。
3. 复位后脱机运行；LCD、时钟、DHT11、数码管均独立工作，不依赖电脑或网页。

### 3.2 启动上位机

关闭串口助手（同一 COM 口只能有一个程序占用）：

```
cd ...\USART_Clock_DHT11_Monitor\Host
py -m pip install -r requirements.txt
py server.py --list
py server.py --port COM5 --http 8765
```

如果要让**板载 LCD/数码管实时显示电脑时间**，加上 `--follow-pc-time`：

```bat
py server.py --port COM5 --http 8765 --follow-pc-time
```

- 开启后上位机每秒把电脑当前时间组成 7 字节包下发，板子收到合法包立即更新时钟，LCD 与数码管随之变化。
- 手动点击网页“校时”时，自动跟随会临时暂停，事务结束后恢复；两条路径都用同一串口锁，不会互相抢端口。
- 期间不要再用串口助手发送任何字节，否则会破坏 7 字节组包边界。
- 停止上位机后板子继续用自己的软件时钟走，断电或复位会回到初始时间。

- 本机浏览器：`http://127.0.0.1:8765/`
- 手机浏览器：`http://电脑局域网IP:8765/`
- 服务监听 `0.0.0.0:8765`，手机与电脑需处于同一 Wi-Fi 或热点网络。
- `py server.py --self-test` 可在无硬件时验证解析、缓存、过期、边界探测（覆盖 1~7 字节错位）与确认逻辑。
- `py server.py --demo --http 8765` 可无硬件预览网页；加 `--demo-fail-at 3` 注入一次传感器错误，加 `--demo-stop-after 3` 停止新样本以观察 7 秒过期。直接双击 `web/index.html` 也能看离线模拟快照。**演示数据为软件模拟，不能作为真实硬件验收证据。**

## 4. 串口协议

### 4.1 下行（电脑 → 开发板）：仍是 7 字节二进制

`年-2000  月  日  星期(1=周一…7=周日)  时  分  秒`

例：`2026-12-01 Tuesday 17:48:25` → `1A 0C 01 02 11 30 19`。无帧头、长度、校验、CRLF。

### 4.2 上行（开发板 → 电脑）：文本行，LF 结束

| 消息 | 示例 | 含义 |
| --- | --- | --- |
| BOOT | `BOOT,USART_Clock_DHT11_Monitor,V2` | 开机提示；上位机据此清除旧校时提示 |
| ENV | `ENV,12,14.2,58.0,OK` | 一次有效采样：序号、温度、相对湿度 |
| ERR | `ERR,DHT11,3` | 一次失败采样：错误码 1=无完整脉冲 2=脉宽错误 3=校验和错误 |
| ACK | `ACK,17` | 每收到 1 字节返回 1 行累计计数（十进制，不回显内容） |
| TIME | `TIME,OK` / `TIME,INVALID` | 每完成一组 7 字节下发后的判定结果 |

**为什么不能继续用旧版二进制 ACK**：上行现在同时有 ENV、ERR、ACK、TIME 多种消息，单个计数字节没有类型和边界，无法区分“已收到字节”与“采样数据/校时结果”，也无法把 TIME 确认关联到具体校时事务。文本行 + LF 给上位机提供了明确帧边界；7 字节下行格式保持不变。

ACK 计数与组包位置独立维护，不能用 `ack % 7` 推字段位置；非法完整包拒绝且不自动错位恢复，这正是校时需要先做 0xFF 探测的原因。

### 4.3 校时事务（POST /api/sync 之后）

1. HTTP 立即返回 **202**，只表示任务已排队，**不是校时成功**。
2. 后台逐字节发送 `0xFF`，等待 `TIME,INVALID`。0xFF 包必然非法；收到它表示一组 7 字节刚结束，此时逐字节等待的组包位置已归零。探测 INVALID 是正常步骤。
3. 再用电脑本地时间生成 7 字节日期包发送。
4. 只有该实际日期包返回 `TIME,OK` 才显示“校时成功”；`TIME,INVALID` 或 3 秒超时均失败，原时钟不变。
5. 同一时刻只允许一个事务，忙时返回 409。开机信息或 ENV 序号回退会清除旧校时提示。

## 5. 上位机状态与接口

| 接口 | 作用 |
| --- | --- |
| `GET /` | 返回手机页面 |
| `GET /api/data` | 返回缓存与状态 JSON，页面每秒请求一次 |
| `GET /api/health` | 健康检查 |
| `POST /api/sync` | 安排校时任务，202 排队 / 409 忙 |

`/api/data` 主要字段：

- `connected`：串口是否打开；拔出 USB 后为 false，且 `sensor_status` 显示 `disconnected`，不会把旧数据标为正常。
- `stale`：距最近一次有效样本是否超过 **7 秒**（或串口断开）；`age_seconds` 给出秒数。
- `sensor_status`：`ok` / `error` / `disconnected` / `unknown`；失败时保留上次有效读数和接收时间。
- `last_sample` / `history`：最新有效样本与历史，**最多 180 条，重启不保留**。
- `sync`：校时事务状态（idle/queued/running/success/failed）与消息。
- `follow`：`--follow-pc-time` 是否开启、已下发次数、最近下发时间和错误信息；网页“电脑时间跟随”一行显示这里。
- `server_time` / `time_source`：电脑时间与来源说明；开启实时跟随后来源显示为“电脑每秒下发，开发板实时跟随”。

## 6. 验收自测（对应课件 T1~T10）

| 编号 | 操作 | 预期结果 | 证据类型 |
| --- | --- | --- | --- |
| T1 | 编译下载，退出调试并运行 | LCD、时钟和采集继续工作 | 实物 |
| T2 | 串口助手观察 ENV 文本 | 每次有效采样形成一条完整 `ENV,...,OK\n` | 实物截图 |
| T3 | 本机访问 HTTP 网页 | 真实数据持续更新，每秒请求缓存 | 本机截图 |
| T4 | 手机访问 `http://电脑IP:8765/` | 与电脑看到相同数据 | 手机截图，记录 IP/端口/网络方式 |
| T5 | 点击网页校时 | 收到 `TIME,OK` 后显示成功；202 时仅显示排队 | 网页 + 串口记录 |
| T6 | 发送非法完整日期（如月 13） | 返回 `TIME,INVALID`，拒绝更新，不破坏原时钟 | 串口记录 |
| T7 | 故障注入传感器错误 | 保留上次读数及时间，显示异常 | 故障副本截图；无真实条件则记“未实测” |
| T8 | 停止有效数据超过 7 秒 | 网页标记过期 | 软件模拟/实物 |
| T9 | 拔出 USB 再插回同一端口 | 显示断开，恢复后重新接收有效数据 | 实物截图 |
| T10 | 停止服务或刷新网页 | 正确提示服务不可用或恢复，不能伪造成功 | 网页截图 |

> 软件模拟结果与真实硬件结果要分别标注；T7 可在测试副本中注入失败返回值，恢复代码后重新下载。没有真实故障条件时记录“未实测”，不能拿模拟通过代替。

## 7. 边界与排错

- 基础版无 RTC：软件时钟午夜只归零时分秒，日期星期保持；断电不保持。
- 校时热点两种方式均需说明 IP、端口 8765 和网络方式：手机开热点电脑连，或电脑开热点手机连；服务始终运行在电脑上。
- 网页显示“串口断开”时，先看黑窗口/网页下方的具体原因；新版本会把 `COM 口不存在`、`pyserial 未安装`、端口被占用等错误直接显示在网页状态栏。
- 排查顺序：关闭串口助手 → 运行 `py -3 server.py --list` → 用列表中的实际端口名重启服务 → 看设备管理器是否还有 USB-SERIAL 设备 → 确认已执行 `py -3 -m pip install -r requirements.txt`。
- 手机关闭不会停止采集：采集在板上，缓存与 HTTP 在电脑，页面只是读取方。
- 分层排错：先 LCD 与采样 → 再 COM 口与 ENV/ACK/TIME 文本 → 最后 HTTP 本机与手机访问。
- 若网页无数据：确认烧的是 V2 HEX、串口助手已关闭、`--port` 正确、串口助手里能看到 `ENV` 行。
- 若板载时间不跟随电脑：确认启动命令带了 `--follow-pc-time`，网页“电脑时间跟随”显示“开启”；确认串口助手已关闭且没有手动发字节；看 `follow.last_error`。
- 若校时一直失败：先确认 0xFF 探测是否收到 `TIME,INVALID`，再确认 7 字节包是否返回 `TIME,OK`；旧版 `pc_set_time.py` 期望二进制 ACK，不能用于 V2。

## 8. 编译方式

- Keil µVision：打开 `.uvprojx`，Build Target（AC6 + MicroLIB 已配置）。
- 命令行：`bash build_ac6.sh`，调用本机 ARM Compiler 6 生成 `build/firmware.hex`，再复制到 Keil 输出目录。
- CubeMX：打开 `.ioc` 核对配置；本项目源码在 CubeMX 用户代码区之外，重新生成前请备份。

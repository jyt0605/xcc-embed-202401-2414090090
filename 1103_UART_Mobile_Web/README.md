# 1103_UART_Mobile_Web

星火 STM32F407ZET6 板载 DHT11 的测量结果一边显示在 LCD 上，一边由 USART1 经 USB1 串口桥发给电脑。电脑持续接收串口数据并在内存中保存最近 180 条有效读数。手机浏览器每秒从电脑的 HTTP 服务查询一次缓存。电脑和手机断开时，板上采样、LCD、计时和按键仍由固件独立运行。

## CubeMX 与 Keil

1. 用 STM32CubeMX 6.13 打开 `1103_UART_Mobile_Web.ioc`。工程使用 STM32CubeF4 V1.28.3，Toolchain / IDE 为 MDK-ARM，已打开 Keep User Code。已有外设代码可以直接编译。修改配置后如需重新生成，先复制工程备份，并核对 `main.c` 用户代码区中的 `ClockMonitor_Init()` 和 `ClockMonitor_Run()`。确认 Keil 工程仍包含 `Board` 分组中的 `clock_monitor.c`、`dht11.c`、`lcd.c`，且包含路径仍有 `..\Board`。每个中断和 HAL 回调入口只保留一份。
2. 用 Keil 打开 `MDK-ARM\1103_UART_Mobile_Web.uvprojx`。目标是 STM32F407ZETx，使用 STM32F4xx_DFP、Arm Compiler 6、C99/C11 和 MicroLIB，启动文件是 Keil 的 `startup_stm32f407xx.s`。Flash 为 `0x08000000` 处的 512 KB，主 SRAM 从 `0x20000000` 起共 128 KB，项目配置把 SRAM1 与 SRAM2 分为两段。F7 构建并生成 HEX。
3. 在 Debug / Utilities 使用 CMSIS-DAP，接口为 SWD，Flash 算法为 `STM32F4xx_512.FLM`。F8 下载后检查 `Verify OK`，复位运行。LCD 上电显示等待校时，DHT11 在约 2.1 秒后开始第一次采集。PE0、PE1、PE2 分别增加时、分、秒。

| 项目 | 实验配置 |
| --- | --- |
| 系统时钟 | HSE 8 MHz，SYSCLK 168 MHz，APB1 定时器时钟 84 MHz |
| TIM6 | PSC 8399、ARR 9999，每秒产生一次中断 |
| TIM7 | PSC 83、ARR 999，每毫秒扫描一位数码管 |
| DHT11 | PC13，开漏释放、EXTI 双边沿，约每 2.1 秒采集一次 |
| FSMC | NE3 数码管、NE4 LCD |
| USART1 | PA9 TX、PA10 RX，115200、8N1、无流控，使用串口中断 |
| 程序下载 | PA13 SWDIO、PA14 SWCLK，独立于串口通信 |

## 运行电脑端与手机端

在本工程目录打开 PowerShell。安装依赖后列出串口，再选开发板的 USB 串口。本机实测为 COM5。

```powershell
py -m pip install -r requirements.txt
py server.py --list
py server.py --port COM5 --http-port 8765 --verbose
```

启动前关闭占用 COM 的串口助手和上一实验的校时脚本。电脑先访问 `http://127.0.0.1:8765/`。手机可开启热点并让电脑连接，也可连接电脑开的移动热点。用 `ipconfig` 查看电脑在该热点接口的 IPv4 地址，手机访问 `http://电脑IPv4:8765/`。测试时记录热点由哪台设备提供、电脑 IPv4、COM 号和端口。如果本机页面正常而手机打不开，先核对热点接口及 Windows 防火墙是否允许手机访问 TCP 8765。

## 串口与校时

| 方向 | 格式和含义 |
| --- | --- |
| 板 → 电脑 | `ENV,12,14.2,58.0,OK\n`，依次为采集序号、温度、相对湿度和有效状态 |
| 板 → 电脑 | `ERR,DHT11,2\n`，2 为超时、3 为脉冲异常、4 为校验失败。保留最后一条读数及其接收时间 |
| 板 → 电脑 | `ACK,17\n`，每收到一个校时字节返回累计计数，255 后回到 0。上位机按 LF 分行并按消息类型处理 |
| 电脑 → 板 | 7 字节二进制，依次为公元年减 2000、月、日、星期 1–7（周一为 1）、时、分、秒 |
| 板 → 电脑 | `TIME,OK\n` 或 `TIME,INVALID\n`，对应完整 7 字节分组的校验结果。开机输出 `Hello World\n` |

旧脚本每次把 ACK 当作一个原始字节读取。现在文本 ACK 包含类型、十进制计数和 LF，串口同时传来 ENV、ERR 和 TIME，因此更新了上位机解析器。

`GET /api/data` 只读缓存，超过 7 秒没有有效样本即标记过期。`POST /api/sync` 返回 HTTP 202 表示已排队。上位机先发送 7 个 `0xFF`，在本轮第 N 个 ACK 后看到探测用的 `TIME,INVALID`，就再发送 N 模 7 个 `0xFF` 补齐分组。然后取电脑当前本地时间并发送 7 字节。只有实际日期包返回 `TIME,OK` 才显示校时成功。整个校时过程共享 3 秒截止时间。复位后软件时钟需重新校时。

## 验收记录

| 项目 | 实测或验证结果 |
| --- | --- |
| 工具链 | CubeMX 6.13 命令行成功载入 STM32F407ZET6 工程。Keil µVision 5.21a 使用本机 ARM Compiler 5.06 构建，0 错误、0 警告，经 CMSIS-DAP 下载并返回 Verify OK。另用 Arm Compiler 6.5 命令行完成全量 C99/MicroLIB 编译和链接。 |
| 正常采集与校时（实板） | COM5 收到 20.3 °C、48.0 %RH。本机网页显示采集序号、接收时间和趋势。点击校时收到开发板 `TIME,OK`。 |
| 校时错位恢复（实板） | 分别预留 0–6 个二进制字节，7 种位置均成功恢复分组并收到真实日期包的 `TIME,OK`。 |
| 传感器失败、过期和恢复（实板） | 经 SWD 暂时屏蔽板上 DHT11 的 EXTI15_10 中断，收到错误码 2，读数及接收时间保留，超出 7 秒后过期。恢复中断后收到新的有效 ENV。 |
| 上位机停止（实板） | 上位机退出后，经 SWD 读取 TIM6 驱动的软件时钟，板上时间从 12:02:31 走到 12:02:34。 |
| 手机尺寸（浏览器验证） | 验证 390 × 844 的布局与浏览器校时。电脑 WLAN 地址 `10.125.117.251:8765` 可在本机访问，实体手机热点连通性待现场验证。 |
| 串口断开与重连（软件模拟） | 注入串口断开错误后，缓存保留旧值，校时请求返回 503。重新开放串口后，服务自动重连并接受新样本。 |

实体拔插验收时，拔掉 USB1，记录网页断开状态和旧值，然后插回并记录 COM 重连、新样本和校时。若 USB1 是板上电源，断开期间可在独立供电条件下观察本地显示。

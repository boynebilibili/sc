# ESP32-S3 环境节点与触摸网关

圆屏网关和圆屏环境节点使用 16 MB Flash、UART0（115200 波特）和 ESP-NOW。开发环境锁定在 nix/flake.lock，使用 ./dev 进入 ESP-IDF 5.5.2，无需全局安装 Python 或工具链。

完整镜像命名为 `esp32s3-角色-屏幕[-采集模式].bin`。角色为 environment 或 gateway，屏幕为 lcd，采集模式为 real 或 demo，仅环境节点使用。

## 快速使用

执行 `./firmware help` 查看固件名称与命令。
默认固件均启用圆屏。gateway 是圆屏网关，demo 是圆屏演示采集，env 是圆屏真实采集。

```bash
./firmware build all
./firmware build gateway
./firmware flash gateway /dev/ttyACM0
```

串口号仅为示例，烧录前用 `ls -l /dev/serial/by-id/` 核对设备。

## 接线

| 固件 | 供电与连接 |
| --- | --- |
| `gateway` 圆屏网关 | 用 USB 数据线连接电脑供电和烧录。LCD、触摸均为板载，通过 ESP-NOW 接收节点数据。 |
| `demo` 圆屏演示采集 | 用 USB 数据线连接电脑供电和烧录。固件生成模拟数据，无需外接 MAX30105。 |
| `env` 圆屏真实采集 | 用 USB 数据线连接电脑，再按下表接 MAX30105 模块。 |

### MAX30105 模块接到真实采集节点

| MAX30105 模块引脚 | 微雪 ESP32-S3-Touch-LCD-1.28 |
| --- | --- |
| SDA | 外接排针 GPIO15 |
| SCL | 外接排针 GPIO16 |
| GND | GND |
| VIN / VCC | 接模块规格要求的电源。仅在模块支持 3.3 V 供电时接 3V3。 |
| INT | 留空，驱动通过 I²C 轮询 FIFO。 |

SDA、SCL 在 ESP32-S3 一侧应上拉到 3.3 V。模块端上拉电压取决于模块设计，若为 5 V，使用带电平转换的接口。外接传感器使用 GPIO15/16，板载触摸保留 GPIO6/7。默认 I²C 地址为 `0x57`，速率为 400 kHz。接线后使用 `./firmware flash env <串口>` 烧录真实采集固件。

## 演示模式

在 Particle monitor 中使用 CONFIG_PARTICLE_DEMO 控制环境固件的数据源。默认关闭，sdkconfig.demo 为独立的 demo 构建启用此项。env 使用 sdkconfig.screen，demo 使用 build/lcd-demo.config，gateway 使用 sdkconfig.gateway。各配置可通过 ./firmware 对应角色 menuconfig 单独调整。已有配置优先于默认值。

演示版跳过 MAX30105 和 I²C 初始化，每 20 ms 生成两组带小幅波动的红光、红外、绿光模拟计数。每 30 秒循环一次，包含平稳、上升、平台和回落。节点每秒发送约 5 组，界面显示“环境演示”，网关串口 source 列为 DEMO。演示值不代表实测数据、烟雾浓度或消防报警。

## 相对烟雾指数

环境节点在 components/smoke/smoke_index.c 中计算。每次启动或采集重启时，应在清洁空气中采集 2 秒（200 组）作为基线 B。B 是红光、红外、绿光之和的平均值。之后每 20 组得到一个新均值 S，指数为 25 × (S − B) / B，四舍五入并限制在 0 到 100。零基线不输出指数。与一秒前相比，变化达到 2 点时显示上升或下降，否则显示平稳。指数是实验性的相对光学变化，未做质量浓度或报警标定。启动时已有烟雾或遮挡会影响基线。

## 真实采集

可在 Particle monitor 中调整 MAX30105 的 I²C 引脚。smoke 组件独占 I²C0，smoke_init 分配资源，smoke_restart 配置 100 Hz 三通道采集，smoke_read 每批读取最多 16 组，smoke_deinit 释放资源。通信失败或 FIFO 溢出后等待 2 秒重试。

smoke_sensor 任务负责采集，smoke_events 输出 CSV 并投递最新数据，espnow_io 负责无线注册和发送。真实数据是 18 位原始 ADC 计数。网关串口 source 列为 MAX30105，valid=0 时通道值无效。传感器离线与节点离线独立判定。

## 主动注册和无线通信

两端使用相同信道，默认为 1。main/procotol.h 定义消息类型，main/wire.h 定义小端自然对齐的帧格式。

1. 未注册的节点每秒广播一次 MSG_HELLO。8 字节 FrameHeader 中 src_id 为 NODE_ENV、dst_id 为 NODE_GATEWAY，len 为 0。网关按发送方 MAC 登记并单播 MSG_ACK，确认类型和序号，result 为 0。
2. 节点收到匹配的注册确认后绑定网关 MAC，改用单播，每秒发送 MSG_HEARTBEAT，携带 8 字节 HeartbeatData。只有已注册的 MAC 可上报数据。连续 3 秒无有效确认时节点重新申请注册。网关连续 3 秒未收到心跳则标记离线。
3. 采集帧为 24 字节。前三字节 SM2 为实测、SD2 为演示，偏移 3 为有效标志。偏移 4、8、12、16 分别是样本序号和红光、红外、绿光，均为小端 uint32。最后 4 字节依次是指数状态、指数、趋势和保留位。状态 0/1/2 分别对应不可用、建立基线、就绪，趋势 0/1/2 对应平稳、上升、下降。网关兼容 SM1 和 SD1 的 20 字节帧，旧帧只提供原始数据。
4. 网关串口列为 mac,sample,valid,red,ir,green,source,index_state,smoke_index,trend。只有 valid=1 且 index_state=2 时才使用指数。

注册自动接受，通信未加密，MAC 过滤不提供身份认证。注册表位于 RAM，最多 12 个不同 MAC，离线记录保留到网关重启。生理节点可按 NODE_PHYSIO 注册并查看心跳信息，本工程未实现生理数据解析。

## 圆屏网关

使用 LVGL 8.3.11。首次编译图形网关时，main/lvgl.cmake 从官方仓库下载源码到 .local/，验证固定 SHA-256，之后可离线复用。无屏节点不需要 LVGL。网关用 8 行 RGB565 缓冲区局部刷新，LVGL 调用集中在 gateway_ui 任务中。

- 系统信息显示网关地址、在线数、信道、运行时间和可用内存。左滑或点底部按钮进入列表。
- 节点列表显示类型、烟雾指数、在线状态和 MAC。每页两条，上下滑动或点左右箭头翻页。点选节点查看信息。
- 环境节点信息显示相对烟雾指数、趋势和最近 30 秒折线。每节点保留 151 个点，纵轴固定 0 到 100，丢样留空。左滑或点“原始数据”查看红光、红外、绿光 ADC 值。
- 右滑返回上一级。传感器故障、失联或数据超过 1.5 秒时隐藏过期数值。触控使用 I²C GPIO6/7，GPIO5 中断和 GPIO13 复位。

圆屏硬件参考[微雪文档](https://docs.waveshare.com/ESP32-S3-Touch-LCD-1.28)，GC9A01A 初始化参考[Espressif esp-bsp](https://github.com/espressif/esp-bsp/blob/master/components/lcd/esp_lcd_gc9a01/esp_lcd_gc9a01.c)。

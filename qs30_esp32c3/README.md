# QS30 ESP32-C3 辉光管时钟

这是基于 ESP-IDF 5.4.2 的 ESP32-C3-WROOM-02U 固件，驱动 PCF8563 RTC、4 个辉光管、两路冒号和六级 74HC595，并提供手机 AP 配网和本机时间同步。

## 编译和烧录

```bash
source /home/fang/esp/v5.4.2/esp-idf/export.sh
idf.py set-target esp32c3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

首次启动会建立开放热点 `QS30-Clock-XXXX`（XXXX 是 SoftAP MAC 的最后两字节），手机连接后访问 [http://192.168.4.1/](http://192.168.4.1/)。网页可同步手机当前本地时间，也可设置 AP 密码。密码为空表示开放热点，非空密码必须为 8–63 字节；保存密码后设备约 2 秒重启。

长按 GPIO9 约 8 秒会清除 AP 密码并重启，RTC 时间不会被清除。GPIO9 是 ESP32-C3 启动绑带引脚，上电或复位时不要按住按键，否则芯片可能进入下载模式。

## 硬件接口

| GPIO | 功能 |
| --- | --- |
| GPIO3 / GPIO4 | PCF8563 SCL / SDA，100 kHz，地址 `0x51` |
| GPIO0 | 状态指示灯，高电平点亮；AP 和网页服务就绪后常亮 |
| GPIO1 | 74HC595 `OE#` 输出使能，低电平使能 |
| GPIO5 / GPIO6 / GPIO7 | 74HC595 DSIN / SHCP / STCP |
| GPIO9 | 按键输入，上拉，低电平有效 |
| GPIO10 | HVEN，默认高电平开启高压 |

显示映射严格按仓库上一级的《硬件连接关系.md》实现，NC 输出永远为 0。数据从第 6 级到第 1 级、每级 Q7 到 Q0 移位，以匹配 DSIN 进入第 1 级的级联方向。`main/board_config.h` 集中定义高压有效电平，如实测硬件逻辑相反，只需修改 `BOARD_HVEN_ACTIVE_LEVEL`。

## HTTP API

- `GET /api/status`：返回 RTC 有效性、日期时间、SSID 和是否加密。
- `POST /api/time`：发送 `{year,month,day,hour,minute,second}`，写入并校验 PCF8563。
- `POST /api/ap`：发送 `{password}`；空字符串清除密码，8–63 字节字符串启用 WPA2。

RTC 无效、I²C 通信失败或时间写入失败时，显示清空并关闭高压。固件不连接外部 Wi‑Fi，也不使用 NTP；网页发送的是手机当前本地时间。

## 安全上电顺序

固件启动后先将 HVEN 置为关闭、OE# 拉高并清空 74HC595，再启用 595 输出，随后初始化 RTC、按键和网络。只有读取到合法 RTC 时间且网络服务启动完成后才开启高压；网络服务就绪时 GPIO0 指示灯点亮。首次接线调试时应先断开高压，只检查 74HC595 位序，再进行带高压测试。

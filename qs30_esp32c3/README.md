# QS30 ESP32-C3 辉光管时钟

这是基于 ESP-IDF 5.4.2 的 ESP32-C3-WROOM-02UN4（4 MB flash）固件，驱动 PCF8563 RTC、4 个辉光管、两路冒号和六级 74HC595，并提供手机 AP 配网、本机时间同步和可选的 Wi-Fi CSI 人体检测。

## 编译和烧录

```bash
source /home/fang/esp/v5.4.2/esp-idf/export.sh
idf.py set-target esp32c3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

首次启动会建立开放热点 `QS30-Clock-XXXX`（XXXX 是 SoftAP MAC 的最后两字节），手机连接后访问 [http://192.168.4.1/](http://192.168.4.1/)。网页可同步手机当前本地时间、设置 AP 密码、配置外部 Wi-Fi 并打开或关闭 CSI 人体检测。外部 Wi-Fi 留空时设备工作在 AP-only 模式；填写外部 Wi-Fi 后设备工作在 APSTA 模式，AP 仍保留用于网页配置，STA 连接外部路由器。密码为空表示开放热点，非空密码必须为 8–63 字节；保存 Wi-Fi 配置或 AP 密码后设备约 2 秒重启。

CSI 人体检测默认关闭，网页打开后设置会保存到 NVS。打开检测后，固件先收集 CSI 数据建立环境基线，只有检测到信号变化才开启高压和辉光管；没有 CSI 数据或检测超时会关闭高压。AP-only 模式没有外部 CSI 信号源，CSI 状态会保持等待外部 Wi-Fi；APSTA 模式下只使用外部路由器 BSSID 的 CSI 数据，不使用设备 AP 或手机连接设备 AP 的流量。检测效果还会受房间布局、信道和天线位置影响。

串口（标签 `csi`，默认 INFO 级别即可看到）会在打开检测时打印判定阈值，之后持续输出调试信息便于调参：校准阶段逐样本打印进度；校准完成后每个样本打印一行 `sample N: metric=… raw_mean=… sc=… run=…`（限速约 20 行/秒，被抑制的样本数会累计显示为 `(+M hidden)`）；每 5 秒打印一行 `status:` 汇总总样本数、窗口速率、metric 的当前/最小/最大值和人体状态；检测到活动时（最快 2 秒一次）和每 15 秒会 dump 各子载波的原始幅值 `amp[…]:` 与基线 `base[…]:`。metric 达到活动阈值（默认 120）视为有人，低于基线更新阈值（默认 60）时缓慢跟踪基线。调试输出默认开启，可通过 `csi_presence_set_debug(false)` 关闭。

长按 GPIO9 约 8 秒会清除 AP 密码并重启，RTC 时间不会被清除。GPIO9 是 ESP32-C3 启动绑带引脚，上电或复位时不要按住按键，否则芯片可能进入下载模式。

## 网页控制台（web/）

网页源码在 `web/` 目录，HTML/TS/CSS 分离（TypeScript 严格模式，`npm run typecheck` 检查），使用 Vite 打包为单文件 HTML，gzip 后写入 `main/root.html.gz` 由固件内嵌：

```bash
cd web
npm install
npm run build   # 生成 main/root.html.gz
```

为节省 flash，固件只内嵌 gzip 版，`/` 路由固定带 `Content-Encoding: gzip` 返回；浏览器和强制门户 WebView 都默认发送 `Accept-Encoding: gzip`，直接可用。用 curl 等工具调试时需加 `--compressed` 参数。页面为辉光管复古风格："走时校准"面板每秒轮询 `/api/status`，实时显示浏览器时间、设备时间及两者的差值（已按请求往返延迟校正，秒级量化误差 ±0.5 s），并按偏差大小以绿/黄/红提示是否需要同步。

背景使用 three.js：顶部"设备时间"是一组按实机 QS30 球形泡照片程序化建模的 3D 辉光管——整块透明亚克力立板（无开孔）前挂四只玻璃泡，泡内为按景深堆叠的线材数字（TubeGeometry 弯丝，点亮自发光、未点亮呈暗色金属剪影），中缝两只氖泡作冒号，底壳为带倒角的阳极氧化铝合金型材，随指针视差；全页另有暖橙辉光尘埃粒子。数字换位带过辉动画，无 WebGL、`prefers-reduced-motion` 或后台标签页时自动降级/暂停渲染，实际渲染约 30 fps 以省电。tree-shaking 后单文件约 602 KiB、gzip 约 156 KiB。

**分区表**：默认 1 MB app 分区装不下 three.js 版页面，工程改用自定义 `partitions.csv`（factory 扩到 1984 KB，`sdkconfig.defaults` 已设 `CONFIG_PARTITION_TABLE_CUSTOM`）。nvs/phy 偏移不变，扩容不丢失已保存的配置；但烧录时必须连同新分区表一起烧（`idf.py flash` 会自动处理，单独只烧 app 会因超出旧分区大小而失败）。

开发调试可运行 `npm run dev`，Vite 会把 `/api` 代理到 `http://192.168.4.1`（需连接设备热点）。修改网页后必须重新 `npm run build` 再 `idf.py build`，内嵌的 HTML 才会更新。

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

- `GET /api/status`：返回 RTC 有效性、日期时间、设备 AP 信息、外部 Wi-Fi 连接状态、CSI 开关、校准状态和人体状态。
- `POST /api/time`：发送 `{year,month,day,hour,minute,second}`，写入并校验 PCF8563。
- `POST /api/ap`：发送 `{password}`；空字符串清除密码，8–63 字节字符串启用 WPA2。
- `POST /api/sta`：发送 `{ssid,password}`；SSID 为空清除外部 Wi-Fi 并切换 AP-only，密码为空表示开放网络，保存后重启应用新模式。
- `GET /api/scan`：扫描周围 AP（约 2 秒），返回按信号强度排序、同名去重后的 `{aps:[{ssid,rssi,auth}]}`；AP-only 模式下会临时切换 APSTA，扫描期间暂停 STA 自动重连。
- `POST /api/csi`：发送 `{enabled:true}` 或 `{enabled:false}`，运行时切换并保存 CSI 人体检测。
- `POST /api/effect`：发送 `{effect:0-3,enabled:true|false}`；`1` 为防中毒巡检，`2` 为逐位漫游，`3` 为数字滚动，设置会保存。
- `POST /api/display`：发送 `{mode:"test",digits:[0,1,2,3],colon:true}` 手动显示四位数字；`{mode:"self_test"}` 执行 0–9 自检；`{mode:"off"}` 关闭辉光管（数码全灭并切断高压）；`{mode:"normal"}` 恢复时钟显示。

RTC 无效、I²C 通信失败或时间写入失败时，正常显示会清空并关闭高压；测试模式和自检模式可用于无 RTC 时检查辉光管。CSI 检测开启但尚未校准、没有收到数据或判定无人时也会关闭高压。固件不使用 NTP；网页发送的是手机当前本地时间。

## 安全上电顺序

固件启动后先将 HVEN 置为关闭、OE# 拉高并清空 74HC595，随后初始化 RTC、按键和网络。只有读取到合法 RTC 时间且网络服务启动完成后才开启高压并启用 595 输出；网络服务就绪时 GPIO0 指示灯点亮。首次接线调试时应先断开高压，只检查 74HC595 位序，再进行带高压测试。

# QS30 ESP32-C3 辉光管时钟

这是基于 ESP-IDF 5.4.2 的 ESP32-C3-WROOM-02UN4（4 MB flash）固件，驱动 PCF8563 RTC、4 个辉光管、两路冒号和六级 74HC595，并提供手机 AP 配网和本机时间同步。

## 编译和烧录

```bash
source /home/fang/esp/v5.4.2/esp-idf/export.sh
idf.py set-target esp32c3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

首次启动会建立开放热点 `QS30-Clock-XXXX`（XXXX 是 SoftAP MAC 的最后两字节），手机连接后访问 [http://192.168.4.1/](http://192.168.4.1/)。网页可同步手机当前本地时间、修改热点名称（SSID）和设置 AP 密码。热点名称为 1–32 字节，清空保存后恢复默认名称；密码为空表示开放热点，非空密码必须为 8–63 字节；保存任意一项后设备约 2 秒重启。

长按 GPIO9 约 8 秒会恢复默认热点名称并清除 AP 密码，然后重启，RTC 时间不会被清除。GPIO9 是 ESP32-C3 启动绑带引脚，上电或复位时不要按住按键，否则芯片可能进入下载模式。

## 网页控制台（web/）

网页源码在 `web/` 目录，HTML/TS/CSS 分离（TypeScript 严格模式，`npm run typecheck` 检查），使用 Vite 打包为单文件 HTML，gzip 后写入 `main/root.html.gz` 由固件内嵌：

```bash
cd web
npm install
npm run build   # 生成 main/root.html.gz
```

为节省 flash，固件只内嵌 gzip 版，`/` 路由固定带 `Content-Encoding: gzip` 返回；浏览器和强制门户 WebView 都默认发送 `Accept-Encoding: gzip`，直接可用。用 curl 等工具调试时需加 `--compressed` 参数。页面为辉光管复古风格："走时校准"面板每秒轮询 `/api/status`，实时显示浏览器时间、设备时间及两者的差值（已按请求往返延迟校正，秒级量化误差 ±0.5 s），并按偏差大小以绿/黄/红提示是否需要同步。

网页采用暖灰暗色展示台、琥珀色控件和响应式双栏布局。顶部使用单个 three.js 画布程序化绘制四只球形玻璃泡、蜂窝阳极网、弯丝数字、氖泡冒号、亚克力背板和倒角铝合金底座，并保留淡蓝底光。模型以美观和数字可读性为主，不是实机的尺寸复刻；支持拖动查看、双击或按钮复位，也支持聚焦画布后用方向键旋转、Home 复位。

预览跟随设备时间及正常 / 手动测试 / 关闭模式；自检期间显示状态提示，不模拟 API 未提供的逐帧数字。设备未连接时明确标注本机时间预览，RTC 无效时熄灭数字。无 WebGL 或上下文丢失时自动显示文字时钟，控制功能仍可用。渲染只在数字、冒号或视角变化时进行，动画上限约 30 fps；模型滚出视口、后台标签页及减少动态效果偏好会暂停相应动画。所有字体与纹理由系统或程序生成，不依赖外部 CDN、模型或图片。构建后 gzip 网页约 156 KiB，以构建日志为准。

状态轮询保留尚未提交的特效选择和测试数字；断线请求带超时保护，避免堆积。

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

- `GET /api/status`：返回 RTC 有效性、日期时间和设备 AP 信息。
- `POST /api/time`：发送 `{year,month,day,hour,minute,second}`，写入并校验 PCF8563。
- `POST /api/ap`：发送 `{ssid}`、`{password}` 或两者，只更新出现的字段；`ssid` 为 1–32 字节的新热点名称，空字符串恢复默认名称 `QS30-Clock-XXXX`；`password` 空字符串清除密码，8–63 字节字符串启用 WPA2。保存后设备约 2 秒重启。
- `POST /api/effect`：发送 `{effect:0-3,enabled:true|false}`；`1` 为防中毒巡检，`2` 为逐位漫游，`3` 为数字滚动，设置会保存。
- `POST /api/display`：发送 `{mode:"test",digits:[0,1,2,3],colon:true}` 手动显示四位数字；`{mode:"self_test"}` 执行 0–9 自检；`{mode:"off"}` 关闭辉光管（数码全灭并切断高压）；`{mode:"normal"}` 恢复时钟显示。

RTC 无效、I²C 通信失败或时间写入失败时，正常显示会清空并关闭高压；测试模式和自检模式可用于无 RTC 时检查辉光管。固件不使用 NTP；网页发送的是手机当前本地时间。

## 安全上电顺序

固件启动后先将 HVEN 置为关闭、OE# 拉高并清空 74HC595，随后初始化 RTC、按键和网络。只有读取到合法 RTC 时间且网络服务启动完成后才开启高压并启用 595 输出；网络服务就绪时 GPIO0 指示灯点亮。首次接线调试时应先断开高压，只检查 74HC595 位序，再进行带高压测试。

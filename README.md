# PaperS3-EInk-Refresh

**墨水屏上的一笔一画，怎样变成面板能执行的驱动序列？**

从 Yitwring 的「最佳」刷新模式提取的 16 灰阶刷新库。比较新旧画面，按每个像素的灰阶变化查波形表，最后生成每轮扫描需要的 2 位驱动码。PaperS3 可直接运行，其他平台可以单独使用差分、分带调度和逐行编码。

[English](docs/English.md) · [算法与移植](docs/algorithm.md) · [下载 Arduino 库](https://github.com/DoYitNow/PaperS3-EInk-Refresh/releases/latest/download/YitBestEPD.zip) · [下载单头文件](https://github.com/DoYitNow/PaperS3-EInk-Refresh/releases/latest/download/YitBestEPD.h) · [离线波形查看器](https://github.com/DoYitNow/PaperS3-EInk-Refresh/releases/latest/download/trace.html)

[![白变黑的双带扫描时序，12 带共 43 次扫描](docs/trace.png)](https://github.com/DoYitNow/PaperS3-EInk-Refresh/releases/latest/download/trace.html)

下载后用浏览器打开 `trace.html`。试试把「双带翻页」切到「输入刷新」，再把旧灰阶从 15 改成 7。扫描次数会从 **43 → 23 → 38**。原因是黑白输入可以略过开头 15 个中性阶段，灰阶变化需要保留完整波形。

## 选一个入口

|你的目标|从这里开始|
|---|---|
|手上没有屏，想看清刷新过程|打开 [波形查看器](docs/trace.html) 或编译 [C 演示](examples/portable/trace.c)|
|M5Stack PaperS3 上直接显示|安装 ZIP，运行 [PaperS3.ino](examples/PaperS3/PaperS3.ino)|
|自有面板，能控制每次扫描的驱动数据|只复制 [YitBestEPD.h](src/YitBestEPD.h)，接入 `yit_stream`|
|模块只提供图片上传、局刷和全刷命令|用 `yit_damage` 找变化行，以 `yit_clean_due` 安排清理，波形交给控制器|

## PaperS3 快速开始

1. Arduino IDE 安装 ESP32 core **3.3.10**，选择 ESP32S3 Dev Module、16 MB Flash 和 **OPI PSRAM**。
2. 用「添加 .ZIP 库」安装发行包。打开 `YitBestEPD → PaperS3` 示例。它会依次显示灰阶条、黑色矩形和矩形中的白色横条。
3. 只允许一个任务控制屏幕。该库直接接管 LCD、GDMA、RMT 和供电。不要同时初始化 `M5.Display`、其他 epdiy 或独立 LCD 驱动。

```cpp
#include <papers3_refresh.h>
#include <cstring>

void setup() {
  auto* frame = papers3::initDisplay();
  if (!frame) return;
  memset(frame, 0xff, 480 * 540);
  for (int y = 220; y < 320; ++y)
    memset(frame + y * 480 + 120, 0, 240);
  bool ok = papers3::refresh();             // 首帧用 history 恢复
  if (!ok) ok = papers3::refresh();         // 保持画面不动，重试一次
  papers3::releasePower();                 // 保留帧，关闭屏幕升压
  if (!ok) papers3::endDisplay();
}
void loop() { delay(1000); }
```

帧缓冲为原生横屏 960 × 540，共 259,200 字节。偶数 x 在低半字节，0 黑、15 白。若已有高半字节在前的 4 位 LGFX 画布，使用 [copyBestFrame / copyBestRows](src/epd/BestFrame.h) 转换。无需安装 M5GFX。

|场景|调用 `papers3::refresh` 的参数（下表省略命名空间）|典型扫描次数|
|---|---|---:|
|初次显示、传输失败后恢复|任意非清理请求|44|
|常规页面|`Update::normal`|38|
|按方向翻页，复现 Yitwring 默认值|`pageTurn(forward, rotation), BandTiming::paired`|43|
|逐带翻页|`Update::bandsDescending` 或 `Update::bandsAscending`|49|
|连续输入|`Update::typing`|黑白 23，含变化灰阶 38|
|清理残影|`Update::clean`|38，若先恢复则最多 82|

次数按有实际驱动的画面计算。相同普通帧会跳过。`refresh` 是同步调用，返回后读取 `papers3::lastTiming()`。可选第三个参数接受 16 字节对齐的完整原生快照，在返回前保持内容和地址稳定。初始化和 `endDisplay()` 应在同一固定核心上执行。

## 其他平台

```sh
git clone https://github.com/DoYitNow/PaperS3-EInk-Refresh.git
cd PaperS3-EInk-Refresh
cc -std=c99 -Isrc examples/portable/trace.c -o trace
./trace
```

这段程序用真实波形在内存中模拟 4 × 12 像素的刷新，无需接线。单头文件不依赖 ESP-IDF、Arduino 或动态分配。移植时请提供目标面板的波形、扫描时钟、行协议和恢复流程，详见[回调示例与边界条件](docs/algorithm.md#移植一块屏)。随库附带的波形和供电时序仅面向 PaperS3。

## 构建和验证

```sh
python3 tests/run.py
arduino-cli compile --fqbn esp32:esp32:esp32s3:PSRAM=opi,FlashSize=16M,FlashMode=qio,USBMode=hwcdc,CDCOnBoot=cdc --library . examples/PaperS3
```

主机测试使用 Python 3、C11 和 C++17 编译器。覆盖波形完整性、灰阶组合、变化区域、旋转、分带顺序、DMA 缓冲和超时注入。`python3 tools/waveforms.py --check` 可独立检查波形，生成的汇编已随库发布。主机测试与交叉编译不能测出残影和实际响应时间。

## 来源与许可

感谢 [awesome-m5stack-paper](https://github.com/esphub-ai/awesome-m5stack-paper/tree/7d255f819d6bf119a67e6480d3325c555769d338/common/components/papers3_refresh) 的刷新控制、分带算法与波形，以及 [epdiy](https://github.com/CmST0us/epdiy/tree/258fc251abd7a330f36eb39df6ba8aff5e7f1df3) 的面板驱动。Yitwring 在此基础上加入完整扫描双缓冲、黑白行加速、输入优化和空闲清理。独立版进一步提取跨平台接口。

单头文件采用 [MIT](LICENSE.core)。完整 PaperS3 库包含 [LGPL-3.0](LICENSE) 驱动，保留[上游 MIT 声明](LICENSE.refresh)。文件归属与修改记录见 [NOTICE](NOTICE.md)。

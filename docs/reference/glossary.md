# RK3568 音视频方案 · 术语详解

本文档对方案中出现的硬件、驱动、编码、传输、工具类名词逐条解释，每条包含"它是什么"与"在本方案中的角色"。
按五层组织：硬件与图像 → Linux 驱动与内存 → 编码 → 封装与传输 → 工具与工程概念。

---

## 一、硬件与图像层

### RK3568（SoC）
瑞芯微的片上系统，四核 Cortex-A55 主频约 2.0GHz，集成 GPU（Mali-G52）、VPU（视频编解码单元）、NPU（0.8 TOPS AI 算力）、ISP（图像信号处理器）。
本项目中 2+32G 指 2GB 内存 + 32GB eMMC，**2GB 内存是最硬的约束**，决定分辨率上限与缓冲策略。

### Cortex-A55
ARM 的能效核（"小核"）。擅长跑通用代码（线程调度、协议栈、封装），不适合实时像素运算。
这是"必须用 VPU 硬编而非 CPU 软编"的根本原因。

### VPU（Video Processing Unit）
SoC 内专门做 H.264/H.265 编解码的硬件电路。特点：功能固定、功耗低、几乎不占 CPU；代价是参数可调范围比软编窄（B 帧、多参考帧支持有限）。

### ISP（Image Signal Processor）
把 sensor 原始 Bayer 数据变成可视图像的模块：去马赛克、自动曝光（AE）、自动白平衡（AWB）、降噪、锐化。
**本项目走 USB 摄像头，ISP 工作在摄像头内部，RK3568 的 ISP 不参与**——这是 UVC 路线省掉大量工作的关键。

### MIPI CSI
摄像头模组到 SoC 的高速串行接口（差分对）。必须匹配 sensor 型号并修改设备树才能使用。
本项目不涉及，但它是"换 MIPI 摄像头难度陡增"的答案。

### UVC（USB Video Class）
USB 官方定义的视频设备类标准。符合 UVC 的摄像头无需厂商驱动，Linux 内核 uvcvideo 模块识别后生成 `/dev/video0`。
这是"插上就能用"背后的机制。

### YUYV / MJPEG
摄像头两种常见输出格式：
- **YUYV**：未压缩的 YUV 4:2:2，每像素 2 字节，画质无损但极占带宽
- **MJPEG**：每帧独立 JPEG 压缩，带宽约省一半以上，但需额外解码一次且有损

### YUV / 4:2:0 / NV12
Y 为亮度，UV 为色度。4:2:0 指一组 2×2 像素共用一套色度，数据量为 RGB 的一半。
**NV12** 是 Y 平面 + UV 交错平面的 4:2:0 排布，也是 MPP 编码器与 H.264 内部的标准工作格式。
1080p 的 NV12 单帧大小 = 1920 × 1080 × 1.5 ≈ 3MB，这个数字是计算内存带宽的基准。

### USB 2.0 带宽与等时传输
USB 2.0 理论 480Mbps，实际可用约 280Mbps。UVC 使用**等时传输（isochronous）**：不保证送达但保证时序，适合视频。
带宽核算：1280×720 YUYV@30 ≈ 55MB/s（约 440Mbps），已超 USB2.0 能力。
**结论：720p 以上基本必须用 MJPEG 格式。**

### UART 串口
板上调试串口，通常 TX/RX/GND 三线，参数 115200 8N1。能看到从 uboot 到内核的完整启动日志。
价值在于：启动失败、驱动报错、内核 panic 这类问题 SSH 无法连接，只有串口能看到原因。

---

## 二、Linux 驱动与内存

### V4L2（Video for Linux 2）
内核统一的视频采集 API。任何摄像头最终表现为 `/dev/videoX` 节点，通过 ioctl 操作：
- `VIDIOC_S_FMT` 设置格式
- `VIDIOC_REQBUFS` 申请缓冲
- `VIDIOC_QBUF` / `VIDIOC_DQBUF` 入队 / 取帧
- `VIDIOC_EXPBUF` 导出 DMABUF 文件描述符

它是"应用软件与具体硬件解耦"的抽象层，也是本项目唯一需要面对的采集接口。

### mmap / read 两种取帧方式
- `read()`：内核把数据拷到用户缓冲区，简单但多一次拷贝
- `mmap()`：用户态直接映射内核缓冲区，单次 `DQBUF` 后直接读内存，无拷贝
本项目采用 mmap 路径（streaming I/O）。

### DMABUF / 零拷贝
DMABUF 是内核中跨设备共享内存的机制，以文件描述符（fd）形式传递。
传统路径：V4L2 缓冲 → 用户态内存 → MPP 输入，存在两次额外拷贝。
DMABUF 路径：V4L2 缓冲的 fd 直接交给 MPP，编码器直接读同一块物理内存，中间两次拷贝消失。
**注意：USB 驱动把数据 DMA 写入内存这一次拷贝在两条路径下都存在，不可能省。**

量化：1080p NV12 单帧 3MB，30fps 下每消除一次拷贝约省 186MB/s 的 DDR 读写流量（读 + 写各 93MB/s），两次约 370MB/s。

### CMA（Contiguous Memory Allocator）
内核预留的连续物理内存池。VPU、ISP、显示控制器等 DMA 设备要求物理连续内存，不能分页。
CMA 不足时 `dmesg` 报分配失败，症状是**采集或编码随机失败、越跑越频繁**。
监控方式：`cat /proc/meminfo | grep Cma`。

### ALSA（Advanced Linux Sound Architecture）
Linux 音频子系统。操作命令为 arecord / aplay，设备节点形如 `/dev/snd/pcmC1D0c`。
- `hw:1,0` 表示第 2 块声卡第 1 个设备，参数必须精确匹配硬件能力
- `plughw:1,0` 允许 ALSA 自动做格式与采样率转换，**入门阶段一律使用 plughw**

### PCM
未压缩的音频采样序列，是音频编码器的输入。
48kHz / 16bit / 单声道 = 每秒 96000 字节（768kbps）。

### DTS（设备树）
描述板上有哪些硬件、如何连接的文本配置。修改 MIPI 摄像头、增加外设时才需要。
UVC 摄像头与 USB 音频均为标准设备，自动枚举，不需要改设备树。

---

## 三、编码层

### 视频编码的基本原理
H.264 靠两件事压缩码率：
- **帧内预测**：同一帧内用左/上相邻像素预测当前块
- **帧间运动补偿**：在参考帧中搜索相似块，只传运动矢量与残差

理解这一点是理解"丢包花屏""关键帧恢复""GOP 设置"的前提。

### I 帧 / P 帧 / B 帧
- **I 帧（关键帧 / IDR）**：不依赖其他帧，可独立解码，体积最大
- **P 帧**：参考前面的帧
- **B 帧**：参考前后双向，压缩率最高但引入额外延迟，实时场景通常禁用

丢包导致花屏的根源是 P/B 帧失去了参考帧。因此实时流必须周期性插入 I 帧，让解码器有机会恢复。

### GOP（Group of Pictures）
两个 I 帧之间的帧数。GOP 越大压缩率越高，但丢包后恢复越慢、新接收端加入等待越久。实时场景常用 1~2 秒。

### Profile / Level
- **Profile**（baseline / main / high）：决定可用编码工具集。baseline 不支持 B 帧与 CABAC，兼容性最好、延迟最低，本项目选用
- **Level**：约束分辨率与帧率的上限组合

### 码率控制（CBR / VBR）
- **CBR**：恒定码率，网络行为可预测，便于观察问题
- **VBR**：恒定质量，画面剧烈变化时码率冲高
本项目 demo 与评测阶段使用 CBR。

### H.264 与 H.265（HEVC）
H.265 同画质约省 30~50% 码率，但编码复杂度更高、老播放器兼容性差。RK3568 两者均硬件支持。
本项目从 H.264 起步，兼容性优先。

### MPP（Media Process Platform）
瑞芯微开源的硬件编解码用户态库（librockchip_mpp），负责把"编码一帧"翻译为 VPU 寄存器操作，并管理码流缓冲。
GStreamer 的 `mpph264enc`、FFmpeg 的 `h264_rkmpp` **都只是 MPP 的封装**。
它是 RK 平台音视频的地基，所有上层工具最终都会落到它身上。

核心对象：
- `MppCtx`：编码器上下文
- `MppFrame`：一帧原始图像，引用计数管理
- `MppPacket`：一段编码后的码流
- `MppBuffer`：物理内存缓冲，可与 DMABUF fd 关联

### 硬编与软编
- **软编（x264）**：使用 CPU 通用指令，参数灵活、画质可精调，但 A55 四核跑 1080p30 基本吃满
- **硬编（VPU/MPP）**：专用电路，CPU 占用可忽略，但参数维度少

实时低延迟场景一律硬编。

### AAC / Opus / G.711
- **G.711（A-law / μ-law）**：64kbps，PCM 的压扩，几乎零延迟零计算，电话音质
- **AAC-LC**：最通用，一帧 1024 采样点（48kHz 下约 21.3ms），64~128kbps 音质良好
- **Opus**：现代低延迟编码，帧长 2.5~60ms 可调（实时常用 20ms），同码率优于 AAC，但兼容性稍差

本项目音频按 G.711 → AAC 的顺序推进：先用 G.711 验证链路，再换 AAC 提升音质。

---

## 四、封装与传输层

### 编码与封装是两件不同的事
- **编码（codec）**：把像素/采样变成压缩数据。H.264、AAC 属于这一层
- **封装（container / mux）**：把多路编码数据按时间戳交织成一条流。MPEG-TS、RTP、MP4 属于这一层

H.264 编码后的裸流（elementary stream, ES）不含时间信息，只能顺序播放；经过封装后才具备 PTS、多路复用、随机接入点。
"ffplay 播不了裸 RTP 流"就是缺少 SDP 描述这层信息。

### PTS / DTS
- **PTS（Presentation Time Stamp）**：该在什么时候显示
- **DTS（Decoding Time Stamp）**：该在什么时候解码

有 B 帧时二者不同，无 B 帧时通常相同。**音视频同步的本质就是让两路 PTS 落在同一条时间轴上。**

### RTP（RFC 3550）
在 UDP 之上增加三样东西：
- **序列号**：检测丢包与乱序
- **时间戳**：90kHz 时钟，用于同步与抖动计算
- **SSRC**：区分多路流

RTP 只负责"贴标号"，不负责数据恢复。

### RTCP SR（Sender Report）
RTP 的伴随控制协议。SR 携带"本路时间戳 ↔ NTP 绝对时间"的映射，接收端据此把音视频放进同一时间轴。
**唇音同步依赖它。双 RTP 流若不配置 SR，两路各自播放，时间一长必然不同步。**

### SDP（Session Description Protocol）
一段纯文本，声明"该流为 H.264、载荷类型 96、监听 5000 端口"。
RTP 本身不自描述，缺少 SDP（或 RTSP 协商）时播放器无法解析码流，典型报错为 `could not find codec parameters`。

### RTSP 与 RTP 的关系
- **RTSP**：控制协议（DESCRIBE / SETUP / PLAY / TEARDOWN），相当于遥控器
- **RTP**：真正传输数据

常说的"RTSP 流" = RTSP 控制 + SDP 描述 + RTP 传输，三者配合。

### RTMP
Adobe 老规范，基于 TCP 长连接，用于向流媒体服务器推流。TCP 重传在丢包时造成延迟累积，不适合超低延迟；优点是穿 NAT 容易、生态成熟。

### WebRTC
浏览器原生实时通信栈，包含 SRTP、ICE/STUN/TURN、拥塞控制、抖动缓冲。可做到 200ms 内延迟，但依赖组件多、服务端成本高，本项目不作为起步方案。

### MPEG-TS
广电体系的传输流容器。固定 188 字节一包，内含 PAT/PMT 表描述有几路流及其编码类型，每路携带自己的 PTS/DTS。
**音视频在同一容器内，同步天然正确**，代价是约 10% 封装开销（188 字节中有效载荷约 184）。
本项目在引入音频后由双路 RTP 切换为单路 MPEG-TS。

### UDP 与 TCP 的选择
视频流宁可丢帧也不要等重传：
- TCP 的重传与队头阻塞会让一次丢包拖慢后续所有帧，延迟雪崩
- UDP 丢一帧只是短暂花屏，等到下一个 I 帧即可恢复

因此实时音视频一律使用 UDP + 应用层补偿策略。

### 抖动缓冲（jitter buffer）
接收端为吸收网络抖动，先缓存一小段时间（几十到几百 ms）再播放。
**缓冲越大越流畅、延迟越高**——这是"低延迟"与"不卡顿"之间的根本权衡。

### FEC / NACK / 码率自适应
丢包对策三板斧：
- **FEC**：发送冗余包，接收端自行修复
- **NACK**：请求重传，低延迟场景常用
- **码率自适应**：依据丢包率与 RTT 调整编码码率

### 时钟漂移（clock skew）
收发两端晶振存在 ppm 级频率差异。表现为长时间播放后缓冲逐渐涨满或抽空；音频侧表现为"口型逐渐不同步"。
解法是接收端做速率补偿（重采样、丢帧）。
本项目音频来自 UVC 麦克风，其采样时钟独立于系统时钟，长时间运行必然遇到，属于已知项而非缺陷。

---

## 五、工具与工程概念

### GStreamer / pipeline / caps
用"水管"隐喻建模：source → filter → sink 串联成 pipeline，元件之间通过 **caps（capability，能力描述）** 协商数据格式。
例：`video/x-raw,width=1280,height=720,framerate=30/1` 即 caps，强制指定格式；`videoconvert` 负责在不匹配的 caps 间转换。
该模型与自研管线（采集线程 → 编码线程 → 发送线程 + 队列）几乎一一对应，因此适合作为脚手架与对照组。

### 常用 GStreamer 元件
| 元件 | 作用 |
|---|---|
| `v4l2src` | 从 /dev/videoX 取帧 |
| `alsasrc` | 从声卡取 PCM |
| `videoconvert` / `audioconvert` | 格式转换（如 YUYV → NV12） |
| `audioresample` | 采样率转换 |
| `mpph264enc` | RK 硬件编码 H.264 |
| `h264parse` | 解析码流、对齐格式（封装前必需） |
| `mpegtsmux` | 音视频复用为 TS |
| `rtph264pay` / `rtpmp2tpay` | 打 RTP 包 |
| `udpsink` | 发送到网络 |

### ffplay 与 VLC
- **ffplay**：FFmpeg 自带最简播放器，`-fflags nobuffer -flags low_delay` 为关闭缓冲、降低延迟的关键开关，报错信息更贴近底层
- **VLC**：傻瓜化，适合快速验证，可调项少

调试期使用 ffplay。

### 端到端延迟的构成
采集缓冲（1 帧）+ 编码（几 ~ 几十 ms）+ 封包 + 网络（局域网 < 5ms）+ 抖动缓冲 + 解码（几 ms）+ 显示刷新（1 帧）。
720p30 下做好零拷贝与低延迟参数，200ms 内可达。**每增加一级缓冲就多一帧 33ms**，这是调延迟时唯一需要盯的账。

### config-interval
RTP 打包参数，控制每隔多少帧重复发送 SPS/PPS（解码参数集）。
设为 1 表示每帧都带，多耗几十字节，换来接收端随时加入都能解码。demo 阶段设为 1。

---

## 六、中英对照速查

| 缩写 | 全称 | 一句话 |
|---|---|---|
| SoC | System on Chip | 集成 CPU/GPU/VPU/NPU 的芯片 |
| VPU | Video Processing Unit | 硬件编解码电路 |
| ISP | Image Signal Processor | 图像处理管线 |
| UVC | USB Video Class | USB 免驱摄像头标准 |
| V4L2 | Video for Linux 2 | Linux 视频采集 API |
| ALSA | Advanced Linux Sound Architecture | Linux 音频子系统 |
| CMA | Contiguous Memory Allocator | 连续物理内存池 |
| DMABUF | DMA Buffer | 跨设备共享内存的文件描述符机制 |
| MPP | Media Process Platform | 瑞芯微硬编硬解用户态库 |
| ES | Elementary Stream | 编码后的裸码流 |
| GOP | Group of Pictures | 两个 I 帧之间的帧数 |
| IDR | Instantaneous Decoder Refresh | 可独立解码的关键帧 |
| PTS | Presentation Time Stamp | 显示时间戳 |
| DTS | Decoding Time Stamp | 解码时间戳 |
| RTP | Real-time Transport Protocol | 实时传输协议 |
| RTCP | RTP Control Protocol | RTP 控制协议 |
| SR | Sender Report | 发送端报告，提供时间映射 |
| SDP | Session Description Protocol | 会话描述 |
| RTSP | Real Time Streaming Protocol | 流控制协议 |
| TS | MPEG Transport Stream | 传输流容器 |
| FEC | Forward Error Correction | 前向纠错 |
| PCM | Pulse Code Modulation | 未压缩音频采样 |

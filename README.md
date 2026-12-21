# RK3568 Low-Latency Audio/Video System

An embedded portfolio project on **RK3568** (4× Cortex-A55, 2 GB RAM, 32 GB eMMC):
a self-developed V4L2 + Rockchip MPP capture/encode pipeline with DMABUF zero-copy,
RTP packetization, and a reproducible benchmarking harness.

The goal is not "make video show up" — that only takes a GStreamer one-liner.
The goal is to own the hard parts: buffer ownership, zero-copy memory paths,
timestamp correctness, backpressure, and measured results.

## Project status

Phase 0 complete: hardware constraints confirmed and reference documentation written.
Implementation starts at M1 (baseline capture with GStreamer as the control group).

## Hardware and environment

| Item | Spec | Impact on design |
|---|---|---|
| Board | RK3568 teardown box | 2 GB RAM is the hard constraint |
| Camera | USB UVC, built-in microphone | Driver-free; separate ALSA card for audio |
| OS | Linux, SSH + UART access | No reflashing; V4L2 / ALSA / MPP available |
| Display | Windows PC over Ethernet | No local rendering on board |

## Architecture

```
USB Camera (UVC)                        USB Microphone (UVC Audio)
      |                                          |
  V4L2 capture                             ALSA capture
      |  DMABUF fd                              |  PCM
      v                                          v
  MPP H.264 encoder (VPU)  ----->  mux (MPEG-TS)  <----- AAC / G.711
      |  elementary stream                       |
      +--------------> RTP / UDP sender <---------+
                            |
                     Ethernet / WiFi
                            |
                  Windows: ffplay or custom receiver
```

## Repository layout

```
src/
├── core/      # pipeline scheduling, bounded queues, backpressure
├── io/        # V4L2 / ALSA capture, UDP send / receive
├── lib/       # MPP wrapper, RTP packetization, MPEG-TS mux
├── include/   # public headers, FFI declarations, error codes
└── utils/     # logging, metrics collection
docs/
└── reference/ # design notes and terminology (Chinese)
```

## Documentation

| Document | Contents |
|---|---|
| [Glossary](docs/reference/glossary.md) | Hardware, driver, codec, transport and tooling terminology |
| [Technical design](docs/reference/design.md) | Architecture, key decisions, milestones, metrics, interview notes |

## Roadmap

| Milestone | Content | Acceptance |
|---|---|---|
| M0 | Environment survey | Device nodes, formats, MPP, CMA confirmed |
| M1 | Baseline pipeline | Stable playback on PC, baseline data recorded |
| M2 | Self-developed V4L2 capture | Single frame dumped, stable fps and timestamps |
| M3 | DMABUF + MPP encoding | Playable stream; mmap vs DMABUF comparison table |
| M4 | Self-developed RTP transport | Real-time playback, latency measured |
| M5 | Audio and muxing | MPEG-TS single stream, acceptable A/V sync |
| M6 | Stability and tuning | 8 h run, zero dropped frames, no leaks |
| M7 | Documentation and demo | Reproducible by a third party |

## Key technical decisions

- **USB UVC instead of MIPI CSI** — no device tree or ISP tuning; depth is recovered through zero-copy and memory-bandwidth analysis.
- **Hardware H.264 encoding via MPP, baseline profile** — A55 software encoding saturates all four cores at 1080p30.
- **DMABUF zero-copy** — removes two copies per frame (about 370 MB/s of DDR traffic at 1080p30). The USB driver DMA write is unavoidable and stays.
- **RTP for video-only, MPEG-TS after audio is added** — a single container keeps audio and video PTS on the same timeline without depending on RTCP SR.
- **C as the main language, Rust for PC-side tooling** — V4L2, ALSA and MPP are first-class C APIs; C is also the expected language for this role.

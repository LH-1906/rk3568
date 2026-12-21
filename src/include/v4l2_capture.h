/*
 * v4l2_capture.h - V4L2 视频采集接口
 *
 * 只负责取帧与归还缓冲，不含线程、编码与协议逻辑。
 * 线程由 core/pipeline.c 持有，调用 cam_get / cam_put 驱动数据流。
 */
#ifndef V4L2_CAPTURE_H
#define V4L2_CAPTURE_H

#include <linux/videodev2.h>
#include <stddef.h>
#include <stdint.h>

#define CAM_MAX_BUF 8 /* mmap 缓冲数量上限 */

/* 取到的一帧 */
struct cam_frame {
    void   *addr;  /* 帧数据地址（mmap 映射） */
    size_t  size;  /* 有效字节数 */
    int     index; /* 缓冲序号，归还时必须带回 */
    int64_t ts_ns; /* 采集时间戳，单位纳秒 */
};

/* 采集设备上下文 */
struct cam {
    int      fd;
    int      width;
    int      height;
    uint32_t pixfmt;
    int      buf_count;
    int      started;
    void    *buf[CAM_MAX_BUF];
    size_t   buf_len[CAM_MAX_BUF];
};

/*
 * 打开设备并完成格式设置、缓冲申请与入队。
 * pixfmt 传 V4L2_PIX_FMT_* 常量；驱动可能调整参数，实际值回写到 c。
 * 返回 0 成功，-1 失败（失败时内部已完成清理）。
 */
int cam_open(struct cam *c, const char *dev, int width, int height,
             uint32_t pixfmt, int buf_count);

/* 启动视频流 */
int cam_start(struct cam *c);

/* 取一帧，阻塞至多 1 秒 */
int cam_get(struct cam *c, struct cam_frame *f);

/* 归还缓冲，处理完帧必须调用 */
int cam_put(struct cam *c, const struct cam_frame *f);

/* 停止视频流、解除映射、关闭设备，可重复调用 */
void cam_close(struct cam *c);

#endif

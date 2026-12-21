/*
 * v4l2_capture.c - V4L2 视频采集实现
 *
 * 流程：open -> QUERYCAP -> S_FMT -> REQBUFS -> QUERYBUF/mmap -> QBUF -> STREAMON
 * 取帧：poll -> DQBUF -> 处理 -> QBUF 归还
 */
#include "v4l2_capture.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define CAM_POLL_MS 1000

/* 统一错误输出，失败落同一个清理点 */
#define CAM_FAIL(msg)                                                  \
    do {                                                               \
        fprintf(stderr, "cam: %s: %s\n", (msg), strerror(errno));       \
        goto fail;                                                     \
    } while (0)

static int cam_set_format(struct cam *c, int width, int height, uint32_t pixfmt)
{
    struct v4l2_format fmt;

    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = (uint32_t)width;
    fmt.fmt.pix.height = (uint32_t)height;
    fmt.fmt.pix.pixelformat = pixfmt;
    fmt.fmt.pix.field = V4L2_FIELD_ANY;

    if (ioctl(c->fd, VIDIOC_S_FMT, &fmt) < 0) {
        printf("cam: S_FMT failed: %s\n", strerror(errno));
        return -1;
    }

    /* 以驱动回写的实际参数为准，不信任入参 */
    c->width = (int)fmt.fmt.pix.width;
    c->height = (int)fmt.fmt.pix.height;
    c->pixfmt = fmt.fmt.pix.pixelformat;
    return 0;
}

static int cam_alloc_buf(struct cam *c, int buf_count)
{
    struct v4l2_requestbuffers req;
    struct v4l2_buffer buf;
    int i;

    memset(&req, 0, sizeof(req));
    req.count = (uint32_t)buf_count;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(c->fd, VIDIOC_REQBUFS, &req) < 0) {
        printf("cam: REQBUFS failed: %s\n", strerror(errno));
        return -1;
    }
    if (req.count < 2) {
        printf("cam: not enough buffers: %u\n", req.count);
        return -1;
    }
    c->buf_count = (int)req.count;

    for (i = 0; i < c->buf_count; i++) {
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = (uint32_t)i;
        if (ioctl(c->fd, VIDIOC_QUERYBUF, &buf) < 0) {
            printf("cam: QUERYBUF %d failed: %s\n", i, strerror(errno));
            return -1;
        }

        c->buf_len[i] = buf.length;
        c->buf[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE,
                         MAP_SHARED, c->fd, buf.m.offset);
        if (c->buf[i] == MAP_FAILED) {
            c->buf[i] = NULL;
            printf("cam: mmap %d failed: %s\n", i, strerror(errno));
            return -1;
        }

        /* 先全部入队，驱动才有缓冲可写 */
        if (ioctl(c->fd, VIDIOC_QBUF, &buf) < 0) {
            printf("cam: QBUF %d failed: %s\n", i, strerror(errno));
            return -1;
        }
    }
    return 0;
}

int cam_open(struct cam *c, const char *dev, int width, int height,
             uint32_t pixfmt, int buf_count)
{
    struct v4l2_capability cap;
    uint32_t caps;

    if (c == NULL || dev == NULL) {
        return -1;
    }
    memset(c, 0, sizeof(*c));
    c->fd = -1;

    if (buf_count < 2 || buf_count > CAM_MAX_BUF) {
        buf_count = 4; /* 太少易丢帧，太多增加延迟 */
    }

    c->fd = open(dev, O_RDWR | O_NONBLOCK);
    if (c->fd < 0) {
        printf("cam: open %s failed: %s\n", dev, strerror(errno));
        return -1;
    }

    memset(&cap, 0, sizeof(cap));
    if (ioctl(c->fd, VIDIOC_QUERYCAP, &cap) < 0) {
        CAM_FAIL("QUERYCAP");
    }

    /* 部分驱动把能力放在 device_caps 里 */
    caps = cap.capabilities;
    if (caps & V4L2_CAP_DEVICE_CAPS) {
        caps = cap.device_caps;
    }
    if (!(caps & V4L2_CAP_VIDEO_CAPTURE) || !(caps & V4L2_CAP_STREAMING)) {
        printf("cam: %s is not a streaming capture device\n", dev);
        goto fail;
    }

    if (cam_set_format(c, width, height, pixfmt) < 0) {
        goto fail;
    }
    if (cam_alloc_buf(c, buf_count) < 0) {
        goto fail;
    }

    printf("cam: %s %dx%d fmt=%.4s bufs=%d\n", dev, c->width, c->height,
           (const char *)&c->pixfmt, c->buf_count);
    return 0;

fail:
    cam_close(c);
    return -1;
}

int cam_start(struct cam *c)
{
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;

    if (c == NULL || c->fd < 0) {
        return -1;
    }
    if (ioctl(c->fd, VIDIOC_STREAMON, &type) < 0) {
        printf("cam: STREAMON failed: %s\n", strerror(errno));
        return -1;
    }
    c->started = 1;
    return 0;
}

int cam_get(struct cam *c, struct cam_frame *f)
{
    struct v4l2_buffer buf;
    struct pollfd pfd;
    int ret;

    if (c == NULL || f == NULL || c->fd < 0) {
        return -1;
    }

    pfd.fd = c->fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    ret = poll(&pfd, 1, CAM_POLL_MS);
    if (ret < 0) {
        printf("cam: poll failed: %s\n", strerror(errno));
        return -1;
    }
    if (ret == 0) {
        printf("cam: poll timeout\n");
        return -1;
    }

    memset(&buf, 0, sizeof(buf));
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    if (ioctl(c->fd, VIDIOC_DQBUF, &buf) < 0) {
        printf("cam: DQBUF failed: %s\n", strerror(errno));
        return -1;
    }

    f->index = (int)buf.index;
    f->addr = c->buf[buf.index];
    /* 压缩格式（如 MJPEG）看 bytesused，裸格式部分驱动给 0 */
    f->size = buf.bytesused ? buf.bytesused : c->buf_len[buf.index];
    f->ts_ns = (int64_t)buf.timestamp.tv_sec * 1000000000LL +
               (int64_t)buf.timestamp.tv_usec * 1000LL;
    return 0;
}

int cam_put(struct cam *c, const struct cam_frame *f)
{
    struct v4l2_buffer buf;

    if (c == NULL || f == NULL || c->fd < 0) {
        return -1;
    }
    if (f->index < 0 || f->index >= c->buf_count) {
        return -1;
    }

    memset(&buf, 0, sizeof(buf));
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.index = (uint32_t)f->index;
    if (ioctl(c->fd, VIDIOC_QBUF, &buf) < 0) {
        printf("cam: return QBUF failed: %s\n", strerror(errno));
        return -1;
    }
    return 0;
}

void cam_close(struct cam *c)
{
    int i;

    if (c == NULL) {
        return;
    }
    if (c->fd >= 0) {
        if (c->started) {
            enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            ioctl(c->fd, VIDIOC_STREAMOFF, &type);
            c->started = 0;
        }
        for (i = 0; i < c->buf_count; i++) {
            if (c->buf[i] != NULL) {
                munmap(c->buf[i], c->buf_len[i]);
                c->buf[i] = NULL;
            }
        }
        close(c->fd);
        c->fd = -1;
    }
    c->buf_count = 0;
}

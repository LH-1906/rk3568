/*
 * v4l2_dump.c - 采集验收工具
 *
 * 抓取若干帧，落盘第一帧，打印实际格式、帧率与时间戳间隔。
 * 用于 M2 里程碑验收：确认分辨率、帧率与时间戳是否正常。
 *
 * 编译（板端）：
 *   gcc -Wall -Wextra -O2 -Isrc/include -o v4l2_dump \
 *       tools/v4l2_dump.c src/io/v4l2_capture.c
 *
 * 用法：
 *   ./v4l2_dump /dev/video0 1280 720
 */
#include "v4l2_capture.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define DUMP_FRAMES 90 /* 约 3 秒 */

static int64_t now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

int main(int argc, char **argv)
{
    const char *dev = (argc > 1) ? argv[1] : "/dev/video0";
    int width = (argc > 2) ? atoi(argv[2]) : 1280;
    int height = (argc > 3) ? atoi(argv[3]) : 720;
    struct cam c;
    struct cam_frame f;
    const char *out;
    int64_t t0, t1, first_ts = 0;
    int frames = 0;
    int saved = 0;
    FILE *fp;

    /* 优先 MJPEG，失败再退 YUYV */
    if (cam_open(&c, dev, width, height, V4L2_PIX_FMT_MJPEG, 4) < 0) {
        printf("MJPEG unavailable, retry with YUYV\n");
        if (cam_open(&c, dev, width, height, V4L2_PIX_FMT_YUYV, 4) < 0) {
            printf("open %s failed\n", dev);
            return 1;
        }
    }

    if (cam_start(&c) < 0) {
        cam_close(&c);
        return 1;
    }

    out = (c.pixfmt == V4L2_PIX_FMT_MJPEG) ? "frame.jpg" : "frame.yuv";
    t0 = now_ns();

    while (frames < DUMP_FRAMES) {
        if (cam_get(&c, &f) < 0) {
            break;
        }
        frames++;

        if (frames == 1) {
            first_ts = f.ts_ns;
            printf("first frame: %zu bytes, ts=%lld ms\n", f.size,
                   (long long)(f.ts_ns / 1000000));
        }

        if (!saved) {
            fp = fopen(out, "wb");
            if (fp == NULL) {
                printf("write %s failed\n", out);
            } else {
                fwrite(f.addr, 1, f.size, fp);
                fclose(fp);
                saved = 1;
                printf("saved %s (%zu bytes)\n", out, f.size);
            }
        }

        cam_put(&c, &f);
    }

    t1 = now_ns();

    if (frames > 0 && t1 > t0) {
        printf("captured %d frames in %.2f s, fps=%.2f\n", frames,
               (double)(t1 - t0) / 1e9,
               (double)frames * 1e9 / (double)(t1 - t0));
        printf("delta(first ts - start) = %lld ms\n",
               (long long)((first_ts - t0) / 1000000));
    } else {
        printf("no frame captured\n");
    }

    cam_close(&c);
    return frames > 0 ? 0 : 1;
}

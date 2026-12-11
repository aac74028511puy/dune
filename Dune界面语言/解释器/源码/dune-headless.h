/*
 * 无头后端：把界面程序的每一帧渲染到内存，按脚本注入输入，
 * 用于自动化测试、PNG 截图与 CI。它和 macOS 窗口共用同一套
 * dune-ui / dune-render 代码，因此截图就是真实渲染结果。
 */
#ifndef DUNE_HEADLESS_H
#define DUNE_HEADLESS_H

#include "dune-ui.h"

typedef struct DuneHeadless DuneHeadless;

DuneHeadless *dui_headless_new(int width, int height, float scale, int frames,
                               const char *events, const char *shot_path,
                               int shot_frame, const char *frame_dir);
DuneBackend *dui_headless_backend(DuneHeadless *h);
int dui_headless_frames(const DuneHeadless *h);
bool dui_headless_shot_written(const DuneHeadless *h);
const char *dui_headless_last_error(const DuneHeadless *h);
/* 程序提前结束时补写最后一帧。 */
void dui_headless_finish(DuneHeadless *h);
void dui_headless_free(DuneHeadless *h);

#endif

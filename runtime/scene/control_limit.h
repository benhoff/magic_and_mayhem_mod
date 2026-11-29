#pragma once
#include "../shadow/win32_min.h"

int control_limit_install(void);
int control_limit_recording(u32 canvas);
void control_limit_glyph(const u32* saved,u32 original_caller,u32 canvas,const void* frame,u32 bytes);

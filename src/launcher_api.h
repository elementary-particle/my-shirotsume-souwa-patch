#pragma once

#include <windows.h>

#ifdef SHIRO_PATCH_BUILD
#define SHIRO_PATCH_API extern "C" __declspec(dllexport)
#else
#define SHIRO_PATCH_API extern "C" __declspec(dllimport)
#endif

SHIRO_PATCH_API int WINAPI ShiroLaunchWithPatch(int argc, wchar_t** argv);

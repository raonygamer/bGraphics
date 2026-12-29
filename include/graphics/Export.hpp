#pragma once

/// Imports the public bGraphics classes and functions from the loaded mod.
#if defined(_WIN32)
#if defined(GRAPHICS_BUILD)
#define GRAPHICS_API __declspec(dllexport)
#else
#define GRAPHICS_API __declspec(dllimport)
#endif
#else
#define GRAPHICS_API __attribute__((visibility("default")))
#endif

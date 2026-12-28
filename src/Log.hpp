#pragma once
#include <android/log.h>

#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "BSDodge", __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  "BSDodge", __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN,  "BSDodge", __VA_ARGS__)

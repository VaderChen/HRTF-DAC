#pragma once

// ap2_core 會通知擴大機開關；GY-PCM5102A 不需要控制
static inline void amp_control_session_connected(void) {}
static inline void amp_control_session_disconnected(void) {}

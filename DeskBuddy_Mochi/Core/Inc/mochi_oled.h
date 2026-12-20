#ifndef MOCHI_OLED_H
#define MOCHI_OLED_H

#include "stm32f4xx_hal.h"
#include <stdint.h>

typedef enum {
    MOCHI_FACE_NORMAL = 0,
    MOCHI_FACE_BLINK,
    MOCHI_FACE_WINK,
    MOCHI_FACE_HAPPY,
    MOCHI_FACE_EXCITED,
    MOCHI_FACE_SLEEPY,
    MOCHI_FACE_FOCUS,
    MOCHI_FACE_LISTEN,
    MOCHI_FACE_ALARM,
    MOCHI_FACE_CURIOUS,
    MOCHI_FACE_COZY
} MochiFace_t;

void MochiOLED_Init(I2C_HandleTypeDef *hi2c);
void MochiOLED_Clear(void);
void MochiOLED_Update(I2C_HandleTypeDef *hi2c);

void MochiOLED_DrawPixel(int x, int y, uint8_t on);
void MochiOLED_DrawHLine(int x, int y, int w, uint8_t on);
void MochiOLED_DrawVLine(int x, int y, int h, uint8_t on);
void MochiOLED_DrawRoundRect(int x0, int y0, int w, int h, int r, uint8_t on);
void MochiOLED_FillRoundRect(int x0, int y0, int w, int h, int r, uint8_t on);

void MochiOLED_DrawChar(int x, int y, char c, uint8_t on, uint8_t scale);
void MochiOLED_DrawString(int x, int y, const char *str, uint8_t on, uint8_t scale);

/**
 * @brief Merender scene lengkap Desk Buddy dengan animasi lirikan mata,
 *        efek Zzz/sparkle, dan bar level mikrofon opsional (0..100).
 */
void MochiOLED_RenderSceneEx(
    I2C_HandleTypeDef *hi2c,
    MochiFace_t face,
    int8_t eye_dx,
    int8_t eye_dy,
    uint8_t anim_frame,
    uint8_t mic_level_pct,
    const char *status_left,
    const char *status_right,
    const char *bubble_line1,
    const char *bubble_line2
);

void MochiOLED_RenderScene(
    I2C_HandleTypeDef *hi2c,
    MochiFace_t face,
    const char *status_left,
    const char *status_right,
    const char *bubble_line1,
    const char *bubble_line2
);

#endif /* MOCHI_OLED_H */

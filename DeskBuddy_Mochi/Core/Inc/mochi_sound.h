#ifndef MOCHI_SOUND_H
#define MOCHI_SOUND_H

#include "stm32f4xx_hal.h"
#include <stdint.h>

typedef enum {
    MOCHI_SFX_STARTUP = 0,
    MOCHI_SFX_HAPPY,
    MOCHI_SFX_EXCITED,
    MOCHI_SFX_WINK,
    MOCHI_SFX_COMFORT,
    MOCHI_SFX_SLEEPY,
    MOCHI_SFX_FOCUS,
    MOCHI_SFX_CONFIRM,
    MOCHI_SFX_CANCEL,
    MOCHI_SFX_CURIOUS,
    MOCHI_SFX_ALARM,
    MOCHI_SFX_CELEBRATE
} MochiSfx_t;

/**
 * @brief Inisialisasi modul suara buzzer pasif dengan timer PWM dan pointer mute audio.
 */
void MochiSound_Init(TIM_HandleTypeDef *htim, uint32_t channel, volatile uint32_t *mute_until_ms);

/**
 * @brief Nada tunggal dengan reset counter timer agar transisi frekuensi bebas glitch.
 */
void MochiSound_Tone(uint16_t freq_hz, uint16_t duration_ms);

/**
 * @brief Efek sapuan frekuensi halus (chirp/slide) khas robot Dasai Mochi.
 */
void MochiSound_Sweep(uint16_t start_hz, uint16_t end_hz, uint16_t duration_ms);

/**
 * @brief Memainkan efek suara emosional bervariasi sesuai konteks interaksi.
 */
void MochiSound_Play(MochiSfx_t sfx, uint8_t variant);

#endif /* MOCHI_SOUND_H */

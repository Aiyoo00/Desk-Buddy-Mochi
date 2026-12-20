#include "mochi_sound.h"

#define BUZZER_TIMER_CLK_HZ 960000UL

static TIM_HandleTypeDef *s_htim = NULL;
static uint32_t s_channel = TIM_CHANNEL_1;
static volatile uint32_t *s_mute_until_ms = NULL;

static void extend_mic_mute(uint16_t duration_ms)
{
    if (s_mute_until_ms != NULL) {
        *s_mute_until_ms = HAL_GetTick() + (uint32_t)duration_ms + 300U;
    }
}

static void set_pwm_freq(uint16_t freq_hz)
{
    if (s_htim == NULL || freq_hz < 80U) {
        return;
    }
    uint32_t arr = (BUZZER_TIMER_CLK_HZ / (uint32_t)freq_hz) - 1U;
    if (arr < 10U) {
        arr = 10U;
    }
    if (arr > 65535U) {
        arr = 65535U;
    }
    __HAL_TIM_SET_AUTORELOAD(s_htim, arr);
    __HAL_TIM_SET_COMPARE(s_htim, s_channel, arr / 2U);
    if (__HAL_TIM_GET_COUNTER(s_htim) >= arr) {
        __HAL_TIM_SET_COUNTER(s_htim, 0U);
    }
}

void MochiSound_Init(TIM_HandleTypeDef *htim, uint32_t channel, volatile uint32_t *mute_until_ms)
{
    s_htim = htim;
    s_channel = channel;
    s_mute_until_ms = mute_until_ms;
}

void MochiSound_Tone(uint16_t freq_hz, uint16_t duration_ms)
{
    if (s_htim == NULL || duration_ms == 0U) {
        return;
    }
    extend_mic_mute(duration_ms);
    if (freq_hz == 0U) {
        HAL_TIM_PWM_Stop(s_htim, s_channel);
        HAL_Delay(duration_ms);
        return;
    }
    set_pwm_freq(freq_hz);
    HAL_TIM_PWM_Start(s_htim, s_channel);
    HAL_Delay(duration_ms);
    HAL_TIM_PWM_Stop(s_htim, s_channel);
}

void MochiSound_Sweep(uint16_t start_hz, uint16_t end_hz, uint16_t duration_ms)
{
    if (s_htim == NULL || duration_ms < 4U) {
        return;
    }
    const uint16_t step_ms = 4U;
    uint16_t steps = duration_ms / step_ms;
    if (steps == 0U) {
        steps = 1U;
    }

    extend_mic_mute(duration_ms);
    set_pwm_freq(start_hz);
    HAL_TIM_PWM_Start(s_htim, s_channel);

    int32_t delta = (int32_t)end_hz - (int32_t)start_hz;
    for (uint16_t i = 0; i <= steps; i++) {
        uint16_t f = (uint16_t)((int32_t)start_hz + (delta * (int32_t)i) / (int32_t)steps);
        set_pwm_freq(f);
        HAL_Delay(step_ms);
    }

    HAL_TIM_PWM_Stop(s_htim, s_channel);
}

void MochiSound_Play(MochiSfx_t sfx, uint8_t variant)
{
    uint8_t v = (uint8_t)(variant % 3U);

    switch (sfx) {
    case MOCHI_SFX_STARTUP:
        MochiSound_Sweep(520, 980, 65);
        HAL_Delay(20);
        MochiSound_Tone(1175, 50);
        MochiSound_Tone(1568, 65);
        MochiSound_Sweep(1400, 2100, 60);
        break;

    case MOCHI_SFX_HAPPY:
        if (v == 0U) {
            MochiSound_Tone(880, 45);
            MochiSound_Tone(1175, 45);
            MochiSound_Sweep(1319, 1760, 75);
        } else if (v == 1U) {
            /* Chirp ganda ceria */
            MochiSound_Sweep(900, 1650, 55);
            HAL_Delay(25);
            MochiSound_Sweep(1100, 1980, 65);
        } else {
            /* Arpeggio riang */
            MochiSound_Tone(1047, 40);
            MochiSound_Tone(1319, 40);
            MochiSound_Tone(1568, 45);
            MochiSound_Tone(2093, 70);
        }
        break;

    case MOCHI_SFX_EXCITED:
        /* Ocehan robot imut ala Mochi / R2-D2 */
        MochiSound_Sweep(700, 1850, 55);
        MochiSound_Sweep(1850, 1100, 40);
        MochiSound_Sweep(1100, 2200, 60);
        HAL_Delay(20);
        MochiSound_Tone(2093, 45);
        break;

    case MOCHI_SFX_WINK:
        MochiSound_Sweep(820, 1520, 45);
        HAL_Delay(20);
        MochiSound_Tone(1976, 40);
        break;

    case MOCHI_SFX_COMFORT:
        if (v == 0U) {
            MochiSound_Tone(784, 75);
            MochiSound_Tone(659, 80);
            MochiSound_Sweep(587, 523, 120);
        } else {
            MochiSound_Sweep(659, 494, 90);
            HAL_Delay(25);
            MochiSound_Tone(523, 120);
        }
        break;

    case MOCHI_SFX_SLEEPY:
        /* Suara menguap turun pelan */
        MochiSound_Sweep(720, 320, 180);
        HAL_Delay(30);
        MochiSound_Sweep(440, 260, 140);
        break;

    case MOCHI_SFX_FOCUS:
        MochiSound_Tone(659, 45);
        MochiSound_Tone(988, 45);
        MochiSound_Sweep(1175, 1568, 70);
        break;

    case MOCHI_SFX_CONFIRM:
        if (v == 0U) {
            MochiSound_Tone(1047, 40);
            MochiSound_Tone(1397, 55);
        } else {
            MochiSound_Sweep(920, 1480, 50);
        }
        break;

    case MOCHI_SFX_CANCEL:
        MochiSound_Tone(659, 45);
        MochiSound_Sweep(523, 330, 85);
        break;

    case MOCHI_SFX_CURIOUS:
        /* Nada naik seperti bertanya "hm?" */
        MochiSound_Sweep(480, 960, 85);
        break;

    case MOCHI_SFX_ALARM:
        MochiSound_Tone(1568, 65);
        HAL_Delay(30);
        MochiSound_Tone(2093, 65);
        HAL_Delay(30);
        MochiSound_Tone(1568, 65);
        break;

    case MOCHI_SFX_CELEBRATE:
        MochiSound_Tone(1047, 55);
        MochiSound_Tone(1319, 55);
        MochiSound_Tone(1568, 55);
        MochiSound_Sweep(1568, 2349, 110);
        break;

    default:
        break;
    }
}

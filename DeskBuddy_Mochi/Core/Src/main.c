/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Desk Buddy Dasai Mochi - Hardware & Internal RTC Baseline
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "usb_device.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "usbd_cdc_if.h"
#include "mochi_ai.h"
#include "mochi_oled.h"
#include "mochi_sound.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
typedef struct {
    uint8_t active;      // 1 = aktif, 0 = kosong
    uint8_t hour;        // 0 - 23
    uint8_t minute;      // 0 - 59
    uint8_t label_id;    // 1: Minum Air, 2: Istirahat, 3: Rapat, 4: Belajar
} ScheduleItem_t;

typedef struct {
    uint32_t magic;
    ScheduleItem_t items[10];
} ScheduleStorage_t;

typedef enum {
    REC_IDLE = 0,
    REC_RECORDING,
    REC_READY
} RecState_t;

typedef enum {
    INPUT_NONE = 0,
    INPUT_WAIT_SCHED_CONFIRM,
    INPUT_SCHED_DIGITS,
    INPUT_SCHED_LABEL,
    INPUT_WAIT_SAVE_CONFIRM
} VoiceInputMode_t;
/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define SCHEDULE_FLASH_ADDR 0x08060000U // Sector 7 (128 KB akhir Flash STM32F411)
#define MAX_SCHEDULES       10
#define SCHEDULE_MAGIC      0x4D4F4348U // Penanda data valid ("MOCH")
#define RTC_SYNC_MAGIC      0x32F2U     // Penanda RTC sudah pernah disinkronkan (Backup Register)
#define VOICE_TRIGGER_THRES 1050        // Ambang pemicu suara (AC setelah DC removal)
#define FOCUS_DURATION_MS   (25UL * 60UL * 1000UL)
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
I2C_HandleTypeDef hi2c1;

I2S_HandleTypeDef hi2s2;
DMA_HandleTypeDef hdma_spi2_rx;

RTC_HandleTypeDef hrtc;

TIM_HandleTypeDef htim2;
TIM_HandleTypeDef htim3;

/* USER CODE BEGIN PV */
// Status perangkat & waktu untuk dipantau di Live Expressions
uint8_t oled_ok = 0;
uint8_t cur_hour = 0, cur_min = 0, cur_sec = 0;

// Buffer DMA untuk mikrofon INMP441 & buffer rekaman 0.8s untuk inferensi AI
uint16_t i2s_dma_buf[1024];
int16_t pcm_tx_buf[128];
int16_t audio_rec_buf[MODEL_MAX_SAMPLES];
volatile uint8_t stream_audio = 0; // 0 = Edge AI offline, 1 = stream PCM ke PC
volatile RecState_t rec_state = REC_IDLE;
volatile uint32_t rec_write_idx = 0;
volatile uint32_t audio_mute_until_ms = 0;
volatile int32_t mic_peak = 0;

// Buffer perintah serial opsional dari PC ('R', 'I', 'T HH MM SS')
volatile uint8_t serial_cmd_ready = 0;
char serial_cmd_buf[32];

// Variabel sensor ultrasonik HC-SR04
volatile uint32_t ic_val1 = 0, ic_val2 = 0, echo_us = 0;
volatile uint8_t is_first_captured = 0;
volatile uint8_t hcsr_echo_done = 0;
float distance_cm = 0.0f;

// Penyimpanan jadwal di RAM & Flash
ScheduleStorage_t my_schedules;
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_DMA_Init(void);
static void MX_I2C1_Init(void);
static void MX_I2S2_Init(void);
static void MX_TIM2_Init(void);
static void MX_TIM3_Init(void);
static void MX_RTC_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
// --- 1. FUNGSI PASSIVE BUZZER (PWM TIM3_CH1 / PA6 via MochiSound) ---
static uint8_t sfx_variant = 0;

void Buzzer_Beep(uint16_t freq_hz, uint16_t duration_ms) {
    MochiSound_Tone(freq_hz, duration_ms);
}

static void Mochi_PlaySfx(MochiSfx_t sfx) {
    MochiSound_Play(sfx, sfx_variant++);
}

// --- 2. CALLBACK SERIAL USB & LOGGING ---
void Mochi_OnSerialRx(const uint8_t *buf, uint32_t len) {
    if (len == 0 || serial_cmd_ready) return;
    uint32_t copy_len = (len < sizeof(serial_cmd_buf) - 1U) ? len : (sizeof(serial_cmd_buf) - 1U);
    memcpy(serial_cmd_buf, buf, copy_len);
    serial_cmd_buf[copy_len] = '\0';
    serial_cmd_ready = 1;
}

static void Mochi_SerialLog(const char *msg) {
    if (stream_audio || msg == NULL) return;
    uint16_t len = (uint16_t)strlen(msg);
    for (uint8_t tries = 0; tries < 5; tries++) {
        uint8_t st = CDC_Transmit_FS((uint8_t *)msg, len);
        if (st == USBD_OK || st == USBD_FAIL) break;
        HAL_Delay(1);
    }
}

// --- 3. CALLBACK MIKROFON INMP441 (I2S2 + DMA) ---
#define PREROLL_BLOCKS 4U
static int16_t s_preroll_buf[PREROLL_BLOCKS][128];
static uint8_t s_preroll_idx = 0;
static uint8_t s_preroll_filled = 0;
static uint8_t s_trigger_pending = 0;

static void Preroll_Push(const int16_t *block) {
    memcpy(s_preroll_buf[s_preroll_idx], block, sizeof(s_preroll_buf[0]));
    s_preroll_idx = (uint8_t)((s_preroll_idx + 1U) % PREROLL_BLOCKS);
    if (s_preroll_filled < PREROLL_BLOCKS) {
        s_preroll_filled++;
    }
}

void Process_I2S_HalfBuffer(uint16_t *buf) {
    int32_t sum = 0;
    for (int i = 0, j = 0; i < 512; i += 4, j++) {
        int16_t sample = (int16_t)buf[i];
        pcm_tx_buf[j] = sample;
        sum += sample;
    }

    int32_t block_mean = sum / 128;
    int32_t max_ac = 0;
    for (int j = 0; j < 128; j++) {
        int32_t ac = (int32_t)pcm_tx_buf[j] - block_mean;
        int32_t abs_val = (ac < 0) ? -ac : ac;
        if (abs_val > max_ac) max_ac = abs_val;
    }
    mic_peak = max_ac;

    if (stream_audio) {
        s_trigger_pending = 0;
        s_preroll_filled = 0;
        s_preroll_idx = 0;
        CDC_Transmit_FS((uint8_t *)pcm_tx_buf, sizeof(pcm_tx_buf));
        return;
    }

    if (rec_state == REC_IDLE) {
        if ((int32_t)(HAL_GetTick() - audio_mute_until_ms) < 0) {
            s_trigger_pending = 0;
            s_preroll_filled = 0;
            s_preroll_idx = 0;
            return;
        }

        if (s_trigger_pending) {
            if (max_ac > (VOICE_TRIGGER_THRES / 2)) {
                /* Onset suara terkonfirmasi (> 16 ms): salin pre-roll + blok saat ini */
                uint32_t write_pos = 0;
                uint8_t start = (s_preroll_filled < PREROLL_BLOCKS) ? 0U : s_preroll_idx;
                for (uint8_t k = 0; k < s_preroll_filled; k++) {
                    uint8_t slot = (uint8_t)((start + k) % PREROLL_BLOCKS);
                    memcpy(&audio_rec_buf[write_pos], s_preroll_buf[slot], sizeof(pcm_tx_buf));
                    write_pos += 128U;
                }
                memcpy(&audio_rec_buf[write_pos], pcm_tx_buf, sizeof(pcm_tx_buf));
                write_pos += 128U;
                rec_write_idx = write_pos;
                s_trigger_pending = 0;
                s_preroll_filled = 0;
                s_preroll_idx = 0;
                rec_state = REC_RECORDING;
                return;
            }
            /* Lonjakan sesaat (ketukan/klik < 8 ms), abaikan */
            s_trigger_pending = 0;
        } else if (max_ac > VOICE_TRIGGER_THRES) {
            s_trigger_pending = 1;
        }

        Preroll_Push(pcm_tx_buf);
    } else if (rec_state == REC_RECORDING) {
        uint32_t rem = MODEL_MAX_SAMPLES - rec_write_idx;
        uint32_t to_copy = (rem < 128U) ? rem : 128U;
        if (to_copy > 0U) {
            memcpy(&audio_rec_buf[rec_write_idx], pcm_tx_buf, to_copy * sizeof(int16_t));
            rec_write_idx += to_copy;
        }
        if (rec_write_idx >= MODEL_MAX_SAMPLES) {
            rec_state = REC_READY;
        }
    }
}

void HAL_I2S_RxHalfCpltCallback(I2S_HandleTypeDef *hi2s) {
    if (hi2s->Instance == SPI2) Process_I2S_HalfBuffer(&i2s_dma_buf[0]);
}

void HAL_I2S_RxCpltCallback(I2S_HandleTypeDef *hi2s) {
    if (hi2s->Instance == SPI2) Process_I2S_HalfBuffer(&i2s_dma_buf[512]);
}

// --- 4. FUNGSI & CALLBACK SENSOR JARAK HC-SR04 (TIM2_CH2) ---
void HAL_TIM_IC_CaptureCallback(TIM_HandleTypeDef *htim) {
    if (htim->Instance == TIM2 && htim->Channel == HAL_TIM_ACTIVE_CHANNEL_2) {
        if (is_first_captured == 0) {
            ic_val1 = HAL_TIM_ReadCapturedValue(htim, TIM_CHANNEL_2);
            is_first_captured = 1;
            __HAL_TIM_SET_CAPTUREPOLARITY(htim, TIM_CHANNEL_2, TIM_INPUTCHANNELPOLARITY_FALLING);
        } else {
            ic_val2 = HAL_TIM_ReadCapturedValue(htim, TIM_CHANNEL_2);
            if (ic_val2 >= ic_val1) echo_us = ic_val2 - ic_val1;
            else echo_us = (65536U - ic_val1) + ic_val2;

            distance_cm = (echo_us * 1.0416f) / 58.0f;
            is_first_captured = 0;
            hcsr_echo_done = 1;
            __HAL_TIM_SET_CAPTUREPOLARITY(htim, TIM_CHANNEL_2, TIM_INPUTCHANNELPOLARITY_RISING);
        }
    }
}

void HCSR04_Trigger(void) {
    /* Reset state capture agar tidak pernah macet pada polaritas falling jika echo hilang */
    __HAL_TIM_DISABLE_IT(&htim2, TIM_IT_CC2);
    is_first_captured = 0;
    hcsr_echo_done = 0;
    __HAL_TIM_SET_CAPTUREPOLARITY(&htim2, TIM_CHANNEL_2, TIM_INPUTCHANNELPOLARITY_RISING);
    __HAL_TIM_CLEAR_FLAG(&htim2, TIM_FLAG_CC2);
    __HAL_TIM_ENABLE_IT(&htim2, TIM_IT_CC2);

    HAL_GPIO_WritePin(TRIG_GPIO_Port, TRIG_Pin, GPIO_PIN_SET);
    uint16_t t0 = (uint16_t)TIM2->CNT;
    while ((uint16_t)((uint16_t)TIM2->CNT - t0) < 12U) {
        /* Tunggu tepat ~12 us menggunakan timer hardware */
    }
    HAL_GPIO_WritePin(TRIG_GPIO_Port, TRIG_Pin, GPIO_PIN_RESET);
}

// --- 5. INTERNAL RTC & PENYIMPAN JADWAL FLASH ---
void InternalRTC_SetTime(uint8_t hours, uint8_t minutes, uint8_t seconds) {
    RTC_TimeTypeDef sTime = {0};
    sTime.Hours   = hours;
    sTime.Minutes = minutes;
    sTime.Seconds = seconds;
    HAL_RTC_SetTime(&hrtc, &sTime, RTC_FORMAT_BIN);
}

void InternalRTC_GetTime(uint8_t *hours, uint8_t *minutes, uint8_t *seconds) {
    RTC_TimeTypeDef sTime = {0};
    RTC_DateTypeDef sDate = {0};
    HAL_RTC_GetTime(&hrtc, &sTime, RTC_FORMAT_BIN);
    HAL_RTC_GetDate(&hrtc, &sDate, RTC_FORMAT_BIN);
    *hours   = sTime.Hours;
    *minutes = sTime.Minutes;
    *seconds = sTime.Seconds;
}

static void I2S2_RestartDMA(void) {
    HAL_I2S_DMAStop(&hi2s2);
    HAL_I2S_DeInit(&hi2s2);
    MX_I2S2_Init();
    s_trigger_pending = 0;
    s_preroll_filled = 0;
    s_preroll_idx = 0;
    rec_state = REC_IDLE;
    rec_write_idx = 0;
    audio_mute_until_ms = HAL_GetTick() + 500U;
    HAL_I2S_Receive_DMA(&hi2s2, i2s_dma_buf, 512);
}

void Flash_SaveSchedules(void) {
    /* Hentikan penuh I2S2 + DMA selama erase Flash agar frame 24-bit tidak bergeser ke LSB */
    HAL_I2S_DMAStop(&hi2s2);
    my_schedules.magic = SCHEDULE_MAGIC;
    HAL_FLASH_Unlock();

    FLASH_EraseInitTypeDef eraseInit = {0};
    uint32_t sectorError = 0;
    eraseInit.TypeErase    = FLASH_TYPEERASE_SECTORS;
    eraseInit.VoltageRange = FLASH_VOLTAGE_RANGE_3;
    eraseInit.Sector       = FLASH_SECTOR_7;
    eraseInit.NbSectors    = 1;

    if (HAL_FLASHEx_Erase(&eraseInit, &sectorError) == HAL_OK) {
        uint32_t *src = (uint32_t *)&my_schedules;
        uint32_t words = sizeof(ScheduleStorage_t) / 4;
        for (uint32_t i = 0; i < words; i++) {
            HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, SCHEDULE_FLASH_ADDR + (i * 4), src[i]);
        }
    }
    HAL_FLASH_Lock();
    I2S2_RestartDMA();
}

void Flash_LoadSchedules(void) {
    ScheduleStorage_t *flash_ptr = (ScheduleStorage_t *)SCHEDULE_FLASH_ADDR;
    if (flash_ptr->magic == SCHEDULE_MAGIC) {
        memcpy(&my_schedules, flash_ptr, sizeof(ScheduleStorage_t));
    } else {
        memset(&my_schedules, 0, sizeof(ScheduleStorage_t));
    }
}

static int8_t Word_ToDigit(const char *word) {
    if (strcmp(word, "nol") == 0)      return 0;
    if (strcmp(word, "satu") == 0)     return 1;
    if (strcmp(word, "dua") == 0)      return 2;
    if (strcmp(word, "tiga") == 0)     return 3;
    if (strcmp(word, "empat") == 0)    return 4;
    if (strcmp(word, "lima") == 0)     return 5;
    if (strcmp(word, "enam") == 0)     return 6;
    if (strcmp(word, "tujuh") == 0)    return 7;
    if (strcmp(word, "delapan") == 0)  return 8;
    if (strcmp(word, "sembilan") == 0) return 9;
    return -1;
}

static uint8_t Word_ToScheduleLabel(const char *word) {
    if (strcmp(word, "minum") == 0 || strcmp(word, "satu") == 0)     return 1U;
    if (strcmp(word, "istirahat") == 0 || strcmp(word, "capek") == 0 || strcmp(word, "dua") == 0) return 2U;
    if (strcmp(word, "rapat") == 0 || strcmp(word, "tiga") == 0)     return 3U;
    if (strcmp(word, "belajar") == 0 || strcmp(word, "fokus") == 0 || strcmp(word, "empat") == 0) return 4U;
    return 0U;
}

static const char *Schedule_GetLabelText(uint8_t label_id) {
    switch (label_id) {
    case 1U: return "MINUM AIR";
    case 2U: return "ISTIRAHAT";
    case 3U: return "RAPAT";
    case 4U: return "BELAJAR";
    default: return "KEGIATAN";
    }
}

static const char *Schedule_GetShortTag(uint8_t label_id) {
    switch (label_id) {
    case 1U: return "MNM";
    case 2U: return "RHT";
    case 3U: return "RPT";
    case 4U: return "BLJ";
    default: return "JDW";
    }
}

static void Schedule_FormatAlarmBubble(
    uint8_t label_id,
    uint8_t hh,
    uint8_t mm,
    char *l1,
    size_t l1_sz,
    char *l2,
    size_t l2_sz
) {
    switch (label_id) {
    case 1U:
        snprintf(l1, l1_sz, "WAKTUNYA MINUM AIR!");
        snprintf(l2, l2_sz, "YUK HIDRASI (%02u:%02u)", hh, mm);
        break;
    case 2U:
        snprintf(l1, l1_sz, "WAKTU ISTIRAHAT!");
        snprintf(l2, l2_sz, "REHAT BENTAR (%02u:%02u)", hh, mm);
        break;
    case 3U:
        snprintf(l1, l1_sz, "WAKTUNYA RAPAT!");
        snprintf(l2, l2_sz, "CEK AGENDA (%02u:%02u)", hh, mm);
        break;
    case 4U:
        snprintf(l1, l1_sz, "WAKTUNYA BELAJAR!");
        snprintf(l2, l2_sz, "AYO FOKUS (%02u:%02u)", hh, mm);
        break;
    default:
        snprintf(l1, l1_sz, "PENGINGAT JADWAL!");
        snprintf(l2, l2_sz, "WAKTUNYA %02u:%02u", hh, mm);
        break;
    }
}

static uint32_t Mochi_NextRand(uint32_t *state, uint32_t entropy) {
    uint32_t x = (*state) ^ entropy;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    if (x == 0U) {
        x = 0xA5A55A5AU;
    }
    *state = x;
    return x;
}

static uint32_t Build_VoiceAllowedMask(VoiceInputMode_t mode, uint8_t digit_count, uint8_t first_digit) {
    uint32_t mask = 0U;
    for (int32_t c = 0; c < MODEL_NUM_CLASSES && c < 32; c++) {
        const char *lbl = MODEL_LABELS[c];
        uint8_t allow = 0U;

        if (mode == INPUT_NONE) {
            if (strcmp(lbl, "mochi") == 0 || strcmp(lbl, "halo") == 0 ||
                strcmp(lbl, "hibur") == 0 || strcmp(lbl, "capek") == 0 ||
                strcmp(lbl, "fokus") == 0 || strcmp(lbl, "jam") == 0 ||
                strcmp(lbl, "jadwal") == 0 || strcmp(lbl, "batal") == 0) {
                allow = 1U;
            }
        } else if (mode == INPUT_WAIT_SCHED_CONFIRM || mode == INPUT_WAIT_SAVE_CONFIRM) {
            if (strcmp(lbl, "ya") == 0 || strcmp(lbl, "ulang") == 0 || strcmp(lbl, "batal") == 0) {
                allow = 1U;
            }
        } else if (mode == INPUT_SCHED_DIGITS) {
            if (strcmp(lbl, "ulang") == 0 || strcmp(lbl, "batal") == 0) {
                allow = 1U;
            } else {
                int8_t d = Word_ToDigit(lbl);
                if (d >= 0) {
                    if (digit_count == 0U && d <= 2) {
                        allow = 1U;
                    } else if (digit_count == 1U && ((first_digit == 2U) ? (d <= 3) : (d <= 9))) {
                        allow = 1U;
                    } else if (digit_count == 2U && d <= 5) {
                        allow = 1U;
                    } else if (digit_count >= 3U && d <= 9) {
                        allow = 1U;
                    }
                }
            }
        } else if (mode == INPUT_SCHED_LABEL) {
            if (strcmp(lbl, "ulang") == 0 || strcmp(lbl, "batal") == 0 || Word_ToScheduleLabel(lbl) > 0U) {
                allow = 1U;
            }
        }

        if (allow) {
            mask |= (1UL << (uint32_t)c);
        }
    }
    return mask;
}
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_DMA_Init();
  MX_I2C1_Init();
  MX_I2S2_Init();
  MX_TIM2_Init();
  MX_TIM3_Init();
  MX_USB_DEVICE_Init();
  MX_RTC_Init();
  /* USER CODE BEGIN 2 */
  // 1. Muat jadwal dari Flash internal & pertahankan jam RTC bila sudah tersinkron di Backup Register
  Flash_LoadSchedules();
  if (HAL_RTCEx_BKUPRead(&hrtc, RTC_BKP_DR0) != RTC_SYNC_MAGIC) {
      InternalRTC_SetTime(8, 0, 0);
  }
  InternalRTC_GetTime(&cur_hour, &cur_min, &cur_sec);

  // 2. Inisialisasi modul suara buzzer & OLED 0.96" di I2C1 (PB6, PB7)
  MochiSound_Init(&htim3, TIM_CHANNEL_1, &audio_mute_until_ms);
  if (HAL_I2C_IsDeviceReady(&hi2c1, (0x3C << 1), 3, 100) == HAL_OK) {
      oled_ok = 1;
      MochiOLED_Init(&hi2c1);
      char boot_time[8];
      snprintf(boot_time, sizeof(boot_time), "%02u:%02u", cur_hour, cur_min);
      MochiOLED_RenderSceneEx(&hi2c1, MOCHI_FACE_EXCITED, 0, 0, 0, 0, boot_time, "SIAP", "HALO! MOCHI SIAP", "KATA: MOCHI/HALO");
  }

  // 3. Nada startup Dasai Mochi
  Mochi_PlaySfx(MOCHI_SFX_STARTUP);

  // 4. Mulai penerimaan audio INMP441 via DMA (512 -> 1024 uint16_t untuk 24-bit)
  HAL_I2S_Receive_DMA(&hi2s2, i2s_dma_buf, 512);

  // 5. Mulai Input Capture sensor HC-SR04 & picu pembacaan awal
  HAL_TIM_IC_Start_IT(&htim2, TIM_CHANNEL_2);
  HCSR04_Trigger();
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  uint32_t blink_until_ms = 0;
  uint8_t double_blink_pending = 0;
  uint32_t next_gaze_ms = HAL_GetTick() + 1800U;
  int8_t eye_dx = 0, eye_dy = 0;
  uint8_t anim_frame = 0;
  uint32_t last_ui_tick = 0;
  uint32_t last_listen_ui = 0;
  uint32_t last_hcsr_tick = HAL_GetTick();
  uint32_t bubble_until_ms = HAL_GetTick() + 3000U;
  MochiFace_t bubble_face = MOCHI_FACE_EXCITED;
  char bubble_l1[24] = "HALO! MOCHI SIAP";
  char bubble_l2[24] = "KATA: MOCHI/HALO";
  uint8_t listen_ui_shown = 0;
  uint8_t phrase_idx = 0;

  uint8_t focus_active = 0;
  uint32_t focus_end_ms = 0;

  VoiceInputMode_t input_mode = INPUT_NONE;
  uint32_t input_deadline_ms = 0;
  uint8_t sched_digits[4] = {0};
  uint8_t sched_digit_count = 0;
  uint8_t sched_label_id = 1;

  uint32_t rng_state = 0x13572468U ^ HAL_GetTick();
  MochiFace_t idle_special_face = MOCHI_FACE_NORMAL;
  uint32_t idle_special_until_ms = 0;
  uint32_t next_idle_special_ms = HAL_GetTick() + 4500U;
  uint32_t next_blink_ms = HAL_GetTick() + 2800U;
  uint8_t rtc_sync_done = 0;
  uint32_t last_time_req_ms = HAL_GetTick();

  uint8_t alarm_active = 0;
  uint32_t alarm_until_ms = 0;
  uint32_t last_alarm_beep = 0;
  int8_t last_alarm_min = -1;

  float dist_smooth = 60.0f;
  uint8_t user_present = 1;
  uint16_t present_streak = 0;
  uint16_t absent_streak = 0;
  uint16_t near_streak = 0;
  uint16_t wave_streak = 0;
  uint32_t wave_cooldown_ms = 0;
  uint32_t posture_cooldown_ms = 0;

  static const int8_t gaze_dx_table[8] = {0, -7, 0, 7, -5, 5, -4, 4};
  static const int8_t gaze_dy_table[8] = {0, 0, -2, 0, -2, -2, 1, 1};
  static const MochiFace_t idle_face_pool[6] = {
      MOCHI_FACE_WINK,
      MOCHI_FACE_HAPPY,
      MOCHI_FACE_CURIOUS,
      MOCHI_FACE_COZY,
      MOCHI_FACE_EXCITED,
      MOCHI_FACE_SLEEPY
  };

  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    uint32_t now = HAL_GetTick();
    InternalRTC_GetTime(&cur_hour, &cur_min, &cur_sec);

    char time_str[10];
    snprintf(time_str, sizeof(time_str), "%02u:%02u", cur_hour, cur_min);

    char mode_str[16];
    if (stream_audio) {
        snprintf(mode_str, sizeof(mode_str), "REC");
    } else if (focus_active) {
        int32_t rem_s = (int32_t)(focus_end_ms - now) / 1000;
        if (rem_s <= 0) {
            focus_active = 0;
            bubble_face = MOCHI_FACE_EXCITED;
            snprintf(bubble_l1, sizeof(bubble_l1), "FOKUS SELESAI!");
            snprintf(bubble_l2, sizeof(bubble_l2), "WAKTU ISTIRAHAT");
            bubble_until_ms = now + 4500U;
            Mochi_PlaySfx(MOCHI_SFX_CELEBRATE);
            snprintf(mode_str, sizeof(mode_str), "SIAP");
        } else {
            if (rem_s > 5999) rem_s = 5999;
            unsigned mm = (unsigned)(rem_s / 60);
            unsigned ss = (unsigned)(rem_s % 60);
            snprintf(mode_str, sizeof(mode_str), "FOKUS %02u:%02u", mm, ss);
        }
    } else if (input_mode != INPUT_NONE) {
        snprintf(mode_str, sizeof(mode_str), "JADWAL");
    } else {
        snprintf(mode_str, sizeof(mode_str), "SIAP");
    }

    // 1. Proses perintah serial opsional dari PC ('R' = raw stream, 'I' = AI, 'T HH MM SS')
    if (serial_cmd_ready) {
        char cmd_local[32];
        memcpy(cmd_local, (const void *)serial_cmd_buf, sizeof(cmd_local));
        serial_cmd_ready = 0;

        if (cmd_local[0] == 'R' || cmd_local[0] == 'r') {
            stream_audio = 1;
            rec_state = REC_IDLE;
        } else if (cmd_local[0] == 'I' || cmd_local[0] == 'i') {
            stream_audio = 0;
            rec_state = REC_IDLE;
        } else if (cmd_local[0] == 'T' || cmd_local[0] == 't') {
            int hh = 0, mm = 0, ss = 0;
            if (sscanf(&cmd_local[1], "%d %d %d", &hh, &mm, &ss) == 3 &&
                hh >= 0 && hh < 24 && mm >= 0 && mm < 60 && ss >= 0 && ss < 60) {
                InternalRTC_SetTime((uint8_t)hh, (uint8_t)mm, (uint8_t)ss);
                HAL_PWR_EnableBkUpAccess();
                HAL_RTCEx_BKUPWrite(&hrtc, RTC_BKP_DR0, RTC_SYNC_MAGIC);
                rtc_sync_done = 1;
                InternalRTC_GetTime(&cur_hour, &cur_min, &cur_sec);
                snprintf(time_str, sizeof(time_str), "%02u:%02u", cur_hour, cur_min);
                bubble_face = MOCHI_FACE_HAPPY;
                snprintf(bubble_l1, sizeof(bubble_l1), "JAM DISINKRONKAN");
                snprintf(bubble_l2, sizeof(bubble_l2), "%02u:%02u:%02u", cur_hour, cur_min, cur_sec);
                bubble_until_ms = now + 3000U;
                char sync_log[48];
                snprintf(sync_log, sizeof(sync_log), "[MOCHI] RTC sync OK: %02u:%02u:%02u\r\n", cur_hour, cur_min, cur_sec);
                Mochi_SerialLog(sync_log);
            }
        }
    }

    // 1b. Minta sinkronisasi waktu otomatis ke PC saat baru menyala (non-blocking)
    if (!rtc_sync_done && !stream_audio && (now - last_time_req_ms >= 3000U)) {
        last_time_req_ms = now;
        Mochi_SerialLog("[MOCHI] REQ_TIME\r\n");
    }

    // 2. Tampilkan animasi & bar level mikrofon real-time selama merekam 0.8 detik
    if (!stream_audio && rec_state == REC_RECORDING) {
        if (!listen_ui_shown || (now - last_listen_ui >= 65U)) {
            listen_ui_shown = 1;
            last_listen_ui = now;
            anim_frame++;
            int32_t pct = (mic_peak * 100) / 4200;
            if (pct < 12) pct = 12;
            if (pct > 100) pct = 100;
            if (oled_ok) {
                MochiOLED_RenderSceneEx(&hi2c1, MOCHI_FACE_LISTEN, 0, -1, anim_frame, (uint8_t)pct,
                                        time_str, mode_str, "MENDENGARKAN...", NULL);
            }
        }
    }

    // 3. Jalankan inferensi Gaussian Naive Bayes saat buffer 0.8s penuh
    if (!stream_audio && rec_state == REC_READY) {
        int64_t dc_sum = 0;
        for (uint32_t i = 0; i < MODEL_MAX_SAMPLES; i++) {
            dc_sum += (int32_t)audio_rec_buf[i];
        }
        int32_t dc_mean = (int32_t)(dc_sum / (int32_t)MODEL_MAX_SAMPLES);
        uint64_t ac_sq_sum = 0;
        for (uint32_t i = 0; i < MODEL_MAX_SAMPLES; i++) {
            int32_t ac = (int32_t)audio_rec_buf[i] - dc_mean;
            ac_sq_sum += (uint64_t)((int64_t)ac * (int64_t)ac);
        }
        uint32_t mean_sq = (uint32_t)(ac_sq_sum / MODEL_MAX_SAMPLES);

        /* Deteksi pergeseran half-word I2S (LSB noise e2 ~ 357 juta) / kabel mic longgar */
        static uint8_t i2s_fault_streak = 0;
        if (mean_sq > 80000000UL) {
            i2s_fault_streak++;
            listen_ui_shown = 0;
            char err_msg[96];
            snprintf(err_msg, sizeof(err_msg),
                     "[MOCHI] ERR: I2S geser/noise penuh (e2=%lu), restart I2S...\r\n",
                     (unsigned long)mean_sq);
            Mochi_SerialLog(err_msg);
            I2S2_RestartDMA();
            if (i2s_fault_streak >= 2U && oled_ok) {
                bubble_face = MOCHI_FACE_CURIOUS;
                snprintf(bubble_l1, sizeof(bubble_l1), "CEK KABEL MIC I2S");
                snprintf(bubble_l2, sizeof(bubble_l2), "RESET I2S...");
                bubble_until_ms = HAL_GetTick() + 2500U;
                MochiOLED_RenderSceneEx(&hi2c1, bubble_face, 0, 0, anim_frame, 0,
                                        time_str, mode_str, bubble_l1, bubble_l2);
                last_ui_tick = HAL_GetTick();
            }
            continue;
        }
        i2s_fault_streak = 0;

        MochiPrediction_t pred;
        uint32_t allowed_mask = Build_VoiceAllowedMask(input_mode, sched_digit_count, sched_digits[0]);
        MochiAI_ClassifyMasked(audio_rec_buf, MODEL_MAX_SAMPLES, allowed_mask, &pred);
        rec_state = REC_IDLE;
        listen_ui_shown = 0;
        audio_mute_until_ms = HAL_GetTick() + 220U;

        int32_t m10 = (int32_t)(pred.margin * 10.0f);
        if (m10 < 0) m10 = 0;
        char log_msg[104];
        snprintf(log_msg, sizeof(log_msg), "[MOCHI] Kata: %s (idx=%d, mode=%d, margin=%d.%d, e2=%lu)\r\n",
                 pred.label, (int)pred.class_idx, (int)input_mode, (int)(m10 / 10), (int)(m10 % 10), (unsigned long)mean_sq);
        Mochi_SerialLog(log_msg);

        const char *w = pred.label;
        phrase_idx = (uint8_t)((phrase_idx + 1U) % 3U);
        bubble_until_ms = HAL_GetTick() + 3800U;
        eye_dx = 0;
        eye_dy = 0;

        if (mean_sq < (140UL * 140UL)) {
            if (input_mode != INPUT_NONE) input_deadline_ms = HAL_GetTick() + 12000U;
            bubble_face = MOCHI_FACE_CURIOUS;
            snprintf(bubble_l1, sizeof(bubble_l1), "SUARA TERLALU PELAN");
            snprintf(bubble_l2, sizeof(bubble_l2), "COBA DEKATKAN MIC");
            Mochi_PlaySfx(MOCHI_SFX_CURIOUS);
        } else if (pred.margin < 4.0f) {
            if (input_mode != INPUT_NONE) input_deadline_ms = HAL_GetTick() + 12000U;
            bubble_face = MOCHI_FACE_NORMAL;
            snprintf(bubble_l1, sizeof(bubble_l1), "HMM? KURANG JELAS");
            snprintf(bubble_l2, sizeof(bubble_l2), "COBA ULANGI YA :)");
            Mochi_PlaySfx(MOCHI_SFX_CURIOUS);
        } else if (strcmp(w, "batal") == 0) {
            focus_active = 0;
            alarm_active = 0;
            input_mode = INPUT_NONE;
            bubble_face = MOCHI_FACE_NORMAL;
            snprintf(bubble_l1, sizeof(bubble_l1), "OKE, DIBATALKAN");
            snprintf(bubble_l2, sizeof(bubble_l2), "KEMBALI SIAP :)");
            Mochi_PlaySfx(MOCHI_SFX_CANCEL);
        } else if (input_mode == INPUT_WAIT_SCHED_CONFIRM) {
            input_deadline_ms = HAL_GetTick() + 12000U;
            if (strcmp(w, "ya") == 0) {
                input_mode = INPUT_SCHED_DIGITS;
                sched_digit_count = 0;
                bubble_face = MOCHI_FACE_LISTEN;
                snprintf(bubble_l1, sizeof(bubble_l1), "SEBUT 4 ANGKA");
                snprintf(bubble_l2, sizeof(bubble_l2), "JAM (HHMM): ____");
                Mochi_PlaySfx(MOCHI_SFX_CONFIRM);
            } else if (strcmp(w, "ulang") == 0) {
                memset(&my_schedules, 0, sizeof(ScheduleStorage_t));
                Flash_SaveSchedules();
                input_mode = INPUT_NONE;
                bubble_face = MOCHI_FACE_NORMAL;
                snprintf(bubble_l1, sizeof(bubble_l1), "JADWAL DIKOSONGKAN");
                snprintf(bubble_l2, sizeof(bubble_l2), "FLASH TERHAPUS");
                Mochi_PlaySfx(MOCHI_SFX_CANCEL);
            } else {
                input_mode = INPUT_NONE;
                bubble_face = MOCHI_FACE_NORMAL;
                snprintf(bubble_l1, sizeof(bubble_l1), "BATAL TAMBAH");
                snprintf(bubble_l2, sizeof(bubble_l2), "JADWAL TETAP");
                Mochi_PlaySfx(MOCHI_SFX_CANCEL);
            }
        } else if (input_mode == INPUT_SCHED_DIGITS) {
            input_deadline_ms = HAL_GetTick() + 12000U;
            int8_t d = Word_ToDigit(w);
            if (strcmp(w, "ulang") == 0) {
                sched_digit_count = 0;
                bubble_face = MOCHI_FACE_LISTEN;
                snprintf(bubble_l1, sizeof(bubble_l1), "DIULANGI...");
                snprintf(bubble_l2, sizeof(bubble_l2), "JAM (HHMM): ____");
                Mochi_PlaySfx(MOCHI_SFX_CANCEL);
            } else if (d >= 0) {
                sched_digits[sched_digit_count++] = (uint8_t)d;
                if (sched_digit_count < 4) {
                    char mask[5] = {'_', '_', '_', '_', '\0'};
                    for (uint8_t i = 0; i < sched_digit_count; i++) {
                        mask[i] = (char)('0' + sched_digits[i]);
                    }
                    bubble_face = MOCHI_FACE_LISTEN;
                    snprintf(bubble_l1, sizeof(bubble_l1), "ANGKA: %d", (int)d);
                    snprintf(bubble_l2, sizeof(bubble_l2), "JAM: %c%c:%c%c", mask[0], mask[1], mask[2], mask[3]);
                    Mochi_PlaySfx(MOCHI_SFX_CONFIRM);
                } else {
                    uint8_t hh = (uint8_t)(sched_digits[0] * 10U + sched_digits[1]);
                    uint8_t mm = (uint8_t)(sched_digits[2] * 10U + sched_digits[3]);
                    if (hh < 24U && mm < 60U) {
                        input_mode = INPUT_SCHED_LABEL;
                        input_deadline_ms = HAL_GetTick() + 15000U;
                        bubble_face = MOCHI_FACE_CURIOUS;
                        snprintf(bubble_l1, sizeof(bubble_l1), "1.MINUM 2.ISTIRAHAT");
                        snprintf(bubble_l2, sizeof(bubble_l2), "3.RAPAT 4.BELAJAR");
                        Mochi_PlaySfx(MOCHI_SFX_CURIOUS);
                    } else {
                        sched_digit_count = 0;
                        bubble_face = MOCHI_FACE_NORMAL;
                        snprintf(bubble_l1, sizeof(bubble_l1), "JAM %02u:%02u SALAH", hh, mm);
                        snprintf(bubble_l2, sizeof(bubble_l2), "ULANGI 4 ANGKA");
                        Mochi_PlaySfx(MOCHI_SFX_CANCEL);
                    }
                }
            } else {
                bubble_face = MOCHI_FACE_LISTEN;
                snprintf(bubble_l1, sizeof(bubble_l1), "SEBUT ANGKA 0-9");
                snprintf(bubble_l2, sizeof(bubble_l2), "DENGAR: %.12s", w);
                Mochi_PlaySfx(MOCHI_SFX_CURIOUS);
            }
        } else if (input_mode == INPUT_SCHED_LABEL) {
            input_deadline_ms = HAL_GetTick() + 15000U;
            if (strcmp(w, "ulang") == 0) {
                input_mode = INPUT_SCHED_DIGITS;
                sched_digit_count = 0;
                bubble_face = MOCHI_FACE_LISTEN;
                snprintf(bubble_l1, sizeof(bubble_l1), "ULANGI WAKTU...");
                snprintf(bubble_l2, sizeof(bubble_l2), "JAM (HHMM): ____");
                Mochi_PlaySfx(MOCHI_SFX_CANCEL);
            } else {
                uint8_t lbl = Word_ToScheduleLabel(w);
                if (lbl > 0U) {
                    uint8_t hh = (uint8_t)(sched_digits[0] * 10U + sched_digits[1]);
                    uint8_t mm = (uint8_t)(sched_digits[2] * 10U + sched_digits[3]);
                    sched_label_id = lbl;
                    input_mode = INPUT_WAIT_SAVE_CONFIRM;
                    bubble_face = MOCHI_FACE_HAPPY;
                    snprintf(bubble_l1, sizeof(bubble_l1), "SIMPAN %02u:%02u ?", hh, mm);
                    snprintf(bubble_l2, sizeof(bubble_l2), "%s (YA/ULG)", Schedule_GetLabelText(sched_label_id));
                    Mochi_PlaySfx(MOCHI_SFX_CONFIRM);
                } else {
                    bubble_face = MOCHI_FACE_LISTEN;
                    snprintf(bubble_l1, sizeof(bubble_l1), "PILIH 1-4 / KEGIATAN");
                    snprintf(bubble_l2, sizeof(bubble_l2), "1MNM 2RHT 3RPT 4BLJ");
                    Mochi_PlaySfx(MOCHI_SFX_CURIOUS);
                }
            }
        } else if (input_mode == INPUT_WAIT_SAVE_CONFIRM) {
            if (strcmp(w, "ya") == 0) {
                uint8_t hh = (uint8_t)(sched_digits[0] * 10U + sched_digits[1]);
                uint8_t mm = (uint8_t)(sched_digits[2] * 10U + sched_digits[3]);
                int slot = 0;
                for (int i = 0; i < MAX_SCHEDULES; i++) {
                    if (!my_schedules.items[i].active) {
                        slot = i;
                        break;
                    }
                }
                my_schedules.items[slot].active = 1;
                my_schedules.items[slot].hour = hh;
                my_schedules.items[slot].minute = mm;
                my_schedules.items[slot].label_id = sched_label_id;
                Flash_SaveSchedules();
                input_mode = INPUT_NONE;
                bubble_face = MOCHI_FACE_EXCITED;
                snprintf(bubble_l1, sizeof(bubble_l1), "DISIMPAN! %02u:%02u", hh, mm);
                snprintf(bubble_l2, sizeof(bubble_l2), "#%d: %s", slot + 1, Schedule_GetLabelText(sched_label_id));
                Mochi_PlaySfx(MOCHI_SFX_CELEBRATE);
            } else if (strcmp(w, "ulang") == 0) {
                input_mode = INPUT_SCHED_DIGITS;
                sched_digit_count = 0;
                input_deadline_ms = HAL_GetTick() + 12000U;
                bubble_face = MOCHI_FACE_LISTEN;
                snprintf(bubble_l1, sizeof(bubble_l1), "ULANGI JADWAL");
                snprintf(bubble_l2, sizeof(bubble_l2), "JAM (HHMM): ____");
                Mochi_PlaySfx(MOCHI_SFX_CANCEL);
            } else {
                input_mode = INPUT_NONE;
                bubble_face = MOCHI_FACE_NORMAL;
                snprintf(bubble_l1, sizeof(bubble_l1), "TIDAK DISIMPAN");
                snprintf(bubble_l2, sizeof(bubble_l2), "KEMBALI SIAP");
                Mochi_PlaySfx(MOCHI_SFX_CANCEL);
            }
        } else {
            /* Perintah suara utama dengan respon ekspresif & bervariasi */
            if (strcmp(w, "mochi") == 0) {
                bubble_face = (phrase_idx == 1U) ? MOCHI_FACE_WINK : MOCHI_FACE_EXCITED;
                if (phrase_idx == 0U) {
                    snprintf(bubble_l1, sizeof(bubble_l1), "YAA! MOCHI DISINI");
                    snprintf(bubble_l2, sizeof(bubble_l2), "ADA YANG BISA?");
                } else if (phrase_idx == 1U) {
                    snprintf(bubble_l1, sizeof(bubble_l1), "HAI! SIAP BANTU!");
                    snprintf(bubble_l2, sizeof(bubble_l2), "COBA: JAM/FOKUS");
                } else {
                    snprintf(bubble_l1, sizeof(bubble_l1), "MOCHI DENGAR :)");
                    snprintf(bubble_l2, sizeof(bubble_l2), "MAU NGAPAIN NIH?");
                }
                Mochi_PlaySfx(MOCHI_SFX_EXCITED);
            } else if (strcmp(w, "halo") == 0) {
                bubble_face = (phrase_idx == 2U) ? MOCHI_FACE_WINK : MOCHI_FACE_HAPPY;
                if (phrase_idx == 0U) {
                    snprintf(bubble_l1, sizeof(bubble_l1), "HALO TEMAN! :)");
                    snprintf(bubble_l2, sizeof(bubble_l2), "SEMANGAT HARI INI");
                } else if (phrase_idx == 1U) {
                    snprintf(bubble_l1, sizeof(bubble_l1), "HAI! APA KABAR?");
                    snprintf(bubble_l2, sizeof(bubble_l2), "SENANG LIHATMU!");
                } else {
                    snprintf(bubble_l1, sizeof(bubble_l1), "HALO JUGA! :D");
                    snprintf(bubble_l2, sizeof(bubble_l2), "AYO KERJA BARENG");
                }
                Mochi_PlaySfx(MOCHI_SFX_HAPPY);
            } else if (strcmp(w, "capek") == 0) {
                bubble_face = MOCHI_FACE_SLEEPY;
                if (phrase_idx == 0U) {
                    snprintf(bubble_l1, sizeof(bubble_l1), "ISTIRAHAT DULU");
                    snprintf(bubble_l2, sizeof(bubble_l2), "MINUM AIR YUK :)");
                } else if (phrase_idx == 1U) {
                    snprintf(bubble_l1, sizeof(bubble_l1), "REBAHAN BENTAR");
                    snprintf(bubble_l2, sizeof(bubble_l2), "JANGAN FORSIR YA");
                } else {
                    snprintf(bubble_l1, sizeof(bubble_l1), "TARIK NAPAS DULU");
                    snprintf(bubble_l2, sizeof(bubble_l2), "MOCHI TEMANIN :)");
                }
                Mochi_PlaySfx(MOCHI_SFX_COMFORT);
            } else if (strcmp(w, "hibur") == 0) {
                bubble_face = MOCHI_FACE_EXCITED;
                if (phrase_idx == 0U) {
                    snprintf(bubble_l1, sizeof(bubble_l1), "KAMU HEBAT BGT!");
                    snprintf(bubble_l2, sizeof(bubble_l2), "TERUS SEMANGAT :)");
                } else if (phrase_idx == 1U) {
                    snprintf(bubble_l1, sizeof(bubble_l1), "CHILL~ KAYA MOCHI");
                    snprintf(bubble_l2, sizeof(bubble_l2), "PASTI BISA KOK!");
                } else {
                    snprintf(bubble_l1, sizeof(bubble_l1), "SENYUM DULU :D");
                    snprintf(bubble_l2, sizeof(bubble_l2), "MOCHI DUKUNG KAMU");
                }
                Mochi_PlaySfx(MOCHI_SFX_EXCITED);
            } else if (strcmp(w, "fokus") == 0) {
                focus_active = 1;
                focus_end_ms = HAL_GetTick() + FOCUS_DURATION_MS;
                bubble_face = MOCHI_FACE_FOCUS;
                snprintf(bubble_l1, sizeof(bubble_l1), "MODE FOKUS 25M!");
                snprintf(bubble_l2, sizeof(bubble_l2), "GAS PRODUKTIF!");
                Mochi_PlaySfx(MOCHI_SFX_FOCUS);
            } else if (strcmp(w, "jam") == 0) {
                bubble_face = MOCHI_FACE_WINK;
                snprintf(bubble_l1, sizeof(bubble_l1), "SEKARANG JAM:");
                snprintf(bubble_l2, sizeof(bubble_l2), "    %02u:%02u:%02u", cur_hour, cur_min, cur_sec);
                Mochi_PlaySfx(MOCHI_SFX_WINK);
            } else if (strcmp(w, "jadwal") == 0) {
                int first_idx = -1;
                int second_idx = -1;
                int active_cnt = 0;
                for (int i = 0; i < MAX_SCHEDULES; i++) {
                    if (my_schedules.items[i].active) {
                        if (first_idx < 0) first_idx = i;
                        else if (second_idx < 0) second_idx = i;
                        active_cnt++;
                    }
                }
                input_mode = INPUT_WAIT_SCHED_CONFIRM;
                input_deadline_ms = HAL_GetTick() + 10000U;
                bubble_face = MOCHI_FACE_HAPPY;
                if (second_idx >= 0) {
                    snprintf(bubble_l1, sizeof(bubble_l1), "J(%d)%02u%02u%s %02u%02u%s",
                             active_cnt,
                             my_schedules.items[first_idx].hour,
                             my_schedules.items[first_idx].minute,
                             Schedule_GetShortTag(my_schedules.items[first_idx].label_id),
                             my_schedules.items[second_idx].hour,
                             my_schedules.items[second_idx].minute,
                             Schedule_GetShortTag(my_schedules.items[second_idx].label_id));
                    snprintf(bubble_l2, sizeof(bubble_l2), "YA:TAMBAH ULG:HAPUS");
                } else if (first_idx >= 0) {
                    snprintf(bubble_l1, sizeof(bubble_l1), "1) %02u:%02u %s",
                             my_schedules.items[first_idx].hour,
                             my_schedules.items[first_idx].minute,
                             Schedule_GetLabelText(my_schedules.items[first_idx].label_id));
                    snprintf(bubble_l2, sizeof(bubble_l2), "YA:TAMBAH ULG:HAPUS");
                } else {
                    snprintf(bubble_l1, sizeof(bubble_l1), "BELUM ADA JADWAL");
                    snprintf(bubble_l2, sizeof(bubble_l2), "TAMBAH? KATA: YA");
                }
                Mochi_PlaySfx(MOCHI_SFX_CONFIRM);
            } else {
                int32_t m10 = (int32_t)(pred.margin * 10.0f);
                if (m10 < 0) m10 = 0;
                bubble_face = MOCHI_FACE_NORMAL;
                snprintf(bubble_l1, sizeof(bubble_l1), "DENGAR: %.12s", w);
                snprintf(bubble_l2, sizeof(bubble_l2), "SKOR MARJIN: %d.%d", (int)(m10 / 10), (int)(m10 % 10));
                Mochi_PlaySfx(MOCHI_SFX_CONFIRM);
            }
        }

        if (oled_ok) {
            MochiOLED_RenderSceneEx(&hi2c1, bubble_face, 0, 0, anim_frame, 0,
                                    time_str, mode_str, bubble_l1, bubble_l2);
            last_ui_tick = HAL_GetTick();
        }
    }

    // Timeout mode input jadwal suara jika pengguna tidak melanjutkan
    if (input_mode != INPUT_NONE && (int32_t)(now - input_deadline_ms) >= 0) {
        input_mode = INPUT_NONE;
    }

    // 4. Cek alarm jadwal dari Flash berdasarkan RTC internal
    if (cur_sec == 0 && (int8_t)cur_min != last_alarm_min) {
        last_alarm_min = (int8_t)cur_min;
        for (int i = 0; i < MAX_SCHEDULES; i++) {
            if (my_schedules.items[i].active &&
                my_schedules.items[i].hour == cur_hour &&
                my_schedules.items[i].minute == cur_min) {
                alarm_active = 1;
                alarm_until_ms = now + 15000U;
                bubble_face = MOCHI_FACE_ALARM;
                Schedule_FormatAlarmBubble(
                    my_schedules.items[i].label_id,
                    cur_hour,
                    cur_min,
                    bubble_l1,
                    sizeof(bubble_l1),
                    bubble_l2,
                    sizeof(bubble_l2)
                );
                bubble_until_ms = now + 15000U;
                char alarm_log[64];
                snprintf(alarm_log, sizeof(alarm_log), "[MOCHI] ALARM #%d: %02u:%02u (%s)\r\n",
                         i + 1, cur_hour, cur_min, Schedule_GetLabelText(my_schedules.items[i].label_id));
                Mochi_SerialLog(alarm_log);
                break;
            }
        }
    }
    if (alarm_active) {
        if ((int32_t)(now - alarm_until_ms) >= 0) {
            alarm_active = 0;
        } else if (now - last_alarm_beep >= 1200U) {
            last_alarm_beep = now;
            Mochi_PlaySfx(MOCHI_SFX_ALARM);
        }
    }

    // 5. Baca sensor jarak HC-SR04 tiap 80 ms (anti-stuck + smoothing + sapaan & lambaian tangan)
    if (rec_state != REC_RECORDING && (now - last_hcsr_tick >= 80U)) {
        last_hcsr_tick = now;

        uint8_t valid_echo = (hcsr_echo_done && distance_cm > 2.0f && distance_cm < 350.0f);
        if (valid_echo) {
            dist_smooth = (0.55f * dist_smooth) + (0.45f * distance_cm);
        } else {
            /* Echo hilang/timeout dianggap jauh agar status pergi tetap terdeteksi */
            dist_smooth = (0.75f * dist_smooth) + (0.25f * 250.0f);
        }

        /* Picu pengukuran berikutnya untuk siklus 80 ms mendatang */
        HCSR04_Trigger();

        if (dist_smooth < 75.0f) {
            present_streak++;
            absent_streak = 0;

            if (!user_present && present_streak >= 2U) {
                user_present = 1;
                wave_cooldown_ms = now + 4000U;
                bubble_face = MOCHI_FACE_EXCITED;
                snprintf(bubble_l1, sizeof(bubble_l1), "HALO! SENANG");
                snprintf(bubble_l2, sizeof(bubble_l2), "KETEMU LAGI :)");
                bubble_until_ms = now + 3500U;
                Mochi_SerialLog("[MOCHI] Pengguna hadir di meja\r\n");
                Mochi_PlaySfx(MOCHI_SFX_EXCITED);
            } else if (dist_smooth < 22.0f) {
                wave_streak++;
                if (dist_smooth < 13.0f) {
                    near_streak++;
                    if (near_streak >= 30U && (int32_t)(now - posture_cooldown_ms) >= 0) {
                        posture_cooldown_ms = now + 30000U;
                        near_streak = 0;
                        wave_streak = 0;
                        bubble_face = MOCHI_FACE_FOCUS;
                        snprintf(bubble_l1, sizeof(bubble_l1), "TERLALU DEKAT!");
                        snprintf(bubble_l2, sizeof(bubble_l2), "JAGA JARAK MATA");
                        bubble_until_ms = now + 3500U;
                        Mochi_PlaySfx(MOCHI_SFX_COMFORT);
                    }
                } else {
                    near_streak = 0;
                }

                /* Interaksi lambaian tangan singkat (< 22 cm) */
                if (wave_streak == 3U && (int32_t)(now - wave_cooldown_ms) >= 0) {
                    wave_cooldown_ms = now + 7000U;
                    bubble_face = MOCHI_FACE_WINK;
                    snprintf(bubble_l1, sizeof(bubble_l1), "HEHE! HAI :D");
                    snprintf(bubble_l2, sizeof(bubble_l2), "MOCHI LIHAT KAMU!");
                    bubble_until_ms = now + 2600U;
                    Mochi_PlaySfx(MOCHI_SFX_WINK);
                }
            } else {
                wave_streak = 0;
                near_streak = 0;
            }
        } else if (dist_smooth >= 95.0f) {
            absent_streak++;
            present_streak = 0;
            near_streak = 0;
            wave_streak = 0;
            if (user_present && absent_streak >= 45U) {
                user_present = 0;
                bubble_face = MOCHI_FACE_SLEEPY;
                snprintf(bubble_l1, sizeof(bubble_l1), "SEPI NIH...");
                snprintf(bubble_l2, sizeof(bubble_l2), "MOCHI BOBO DULU");
                bubble_until_ms = now + 2200U;
                Mochi_SerialLog("[MOCHI] Pengguna pergi -> mode tidur\r\n");
                Mochi_PlaySfx(MOCHI_SFX_SLEEPY);
            }
        }
    }

    // 6. Animasi OLED non-blocking (kedip alami, lirikan mata, dan efek bubble aktif)
    if (oled_ok && rec_state != REC_RECORDING) {
        if ((int32_t)(bubble_until_ms - now) > 0) {
            if (now - last_ui_tick >= 180U) {
                last_ui_tick = now;
                anim_frame++;
                MochiOLED_RenderSceneEx(&hi2c1, bubble_face, 0, 0, anim_frame, 0,
                                        time_str, mode_str, bubble_l1, bubble_l2);
            }
        } else {
            /* Animasi acak & lirikan mata alami saat mode diam (ala Mochi) */
            uint8_t idle_special_active = (user_present && !focus_active && !alarm_active &&
                                           input_mode == INPUT_NONE &&
                                           (int32_t)(idle_special_until_ms - now) > 0);

            if (user_present && !focus_active && !idle_special_active && (int32_t)(now - next_gaze_ms) >= 0) {
                uint32_t r = Mochi_NextRand(&rng_state, now ^ (uint32_t)mic_peak);
                uint8_t g_idx = (uint8_t)(r % 8U);
                eye_dx = gaze_dx_table[g_idx];
                eye_dy = gaze_dy_table[g_idx];
                next_gaze_ms = now + 1400U + ((r >> 8) % 2000U);
            } else if (!user_present || focus_active) {
                eye_dx = 0;
                eye_dy = 0;
                idle_special_until_ms = 0;
            }

            /* Picu variasi ekspresi acak berkala saat idle */
            if (user_present && !focus_active && !alarm_active && input_mode == INPUT_NONE &&
                !idle_special_active && (int32_t)(now - next_idle_special_ms) >= 0) {
                uint32_t r = Mochi_NextRand(&rng_state, now ^ ((uint32_t)mic_peak << 3));
                idle_special_face = idle_face_pool[r % 6U];
                uint32_t dur = 1100U + ((r >> 4) % 900U);
                idle_special_until_ms = now + dur;
                next_idle_special_ms = idle_special_until_ms + 4500U + ((r >> 12) % 5000U);
                idle_special_active = 1;

                if (idle_special_face == MOCHI_FACE_WINK || idle_special_face == MOCHI_FACE_CURIOUS) {
                    eye_dx = ((r >> 3) & 1U) ? 4 : -4;
                    eye_dy = 0;
                } else {
                    eye_dx = 0;
                    eye_dy = 0;
                }
            }

            /* Jadwalkan kedipan mata non-blocking dengan interval acak */
            if (!idle_special_active && (int32_t)(now - blink_until_ms) >= 0 && (int32_t)(now - next_blink_ms) >= 0) {
                uint32_t r = Mochi_NextRand(&rng_state, now);
                blink_until_ms = now + 90U;
                next_blink_ms = now + 2200U + (r % 2400U);
                double_blink_pending = ((r & 3U) == 0U) ? 1U : 0U;
            } else if (double_blink_pending && (int32_t)(now - blink_until_ms) >= 90) {
                double_blink_pending = 0;
                blink_until_ms = now + 85U;
            }

            uint8_t is_blinking = (!idle_special_active && (int32_t)(blink_until_ms - now) > 0);
            uint32_t ui_period = is_blinking ? 45U : (idle_special_active ? 180U : 220U);
            if (now - last_ui_tick >= ui_period) {
                last_ui_tick = now;
                anim_frame++;
                MochiFace_t idle_face;
                if (!user_present) {
                    idle_face = MOCHI_FACE_SLEEPY;
                } else if (focus_active) {
                    idle_face = MOCHI_FACE_FOCUS;
                } else if (is_blinking) {
                    idle_face = MOCHI_FACE_BLINK;
                } else if (idle_special_active) {
                    idle_face = idle_special_face;
                } else {
                    idle_face = MOCHI_FACE_NORMAL;
                }
                const char *idle_mode_str = (focus_active || input_mode != INPUT_NONE || stream_audio) ? mode_str : NULL;
                MochiOLED_RenderSceneEx(&hi2c1, idle_face, eye_dx, eye_dy, anim_frame, 0,
                                        time_str, idle_mode_str, NULL, NULL);
            }
        }
    }

    HAL_Delay(15);
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_LSI|RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.LSIState = RCC_LSI_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLM = 25;
  RCC_OscInitStruct.PLL.PLLN = 192;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = 4;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_3) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief I2C1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C1_Init(void)
{

  /* USER CODE BEGIN I2C1_Init 0 */

  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.ClockSpeed = 400000;
  hi2c1.Init.DutyCycle = I2C_DUTYCYCLE_2;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */

}

/**
  * @brief I2S2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2S2_Init(void)
{

  /* USER CODE BEGIN I2S2_Init 0 */

  /* USER CODE END I2S2_Init 0 */

  /* USER CODE BEGIN I2S2_Init 1 */

  /* USER CODE END I2S2_Init 1 */
  hi2s2.Instance = SPI2;
  hi2s2.Init.Mode = I2S_MODE_MASTER_RX;
  hi2s2.Init.Standard = I2S_STANDARD_PHILIPS;
  hi2s2.Init.DataFormat = I2S_DATAFORMAT_24B;
  hi2s2.Init.MCLKOutput = I2S_MCLKOUTPUT_DISABLE;
  hi2s2.Init.AudioFreq = I2S_AUDIOFREQ_16K;
  hi2s2.Init.CPOL = I2S_CPOL_LOW;
  hi2s2.Init.ClockSource = I2S_CLOCK_PLL;
  hi2s2.Init.FullDuplexMode = I2S_FULLDUPLEXMODE_DISABLE;
  if (HAL_I2S_Init(&hi2s2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2S2_Init 2 */

  /* USER CODE END I2S2_Init 2 */

}

/**
  * @brief RTC Initialization Function
  * @param None
  * @retval None
  */
static void MX_RTC_Init(void)
{

  /* USER CODE BEGIN RTC_Init 0 */

  /* USER CODE END RTC_Init 0 */

  RTC_TimeTypeDef sTime = {0};
  RTC_DateTypeDef sDate = {0};

  /* USER CODE BEGIN RTC_Init 1 */

  /* USER CODE END RTC_Init 1 */

  /** Initialize RTC Only
  */
  hrtc.Instance = RTC;
  hrtc.Init.HourFormat = RTC_HOURFORMAT_24;
  hrtc.Init.AsynchPrediv = 127;
  hrtc.Init.SynchPrediv = 255;
  hrtc.Init.OutPut = RTC_OUTPUT_DISABLE;
  hrtc.Init.OutPutPolarity = RTC_OUTPUT_POLARITY_HIGH;
  hrtc.Init.OutPutType = RTC_OUTPUT_TYPE_OPENDRAIN;
  if (HAL_RTC_Init(&hrtc) != HAL_OK)
  {
    Error_Handler();
  }

  /* USER CODE BEGIN Check_RTC_BKUP */
  /* Kalibrasi prescaler RTC ke LSI ~32 kHz (128 * 250 = 32000 Hz) */
  hrtc.Init.SynchPrediv = 249;
  HAL_RTC_Init(&hrtc);
  if (HAL_RTCEx_BKUPRead(&hrtc, RTC_BKP_DR0) == RTC_SYNC_MAGIC) {
    return;
  }
  /* USER CODE END Check_RTC_BKUP */

  /** Initialize RTC and set the Time and Date
  */
  sTime.Hours = 0x0;
  sTime.Minutes = 0x0;
  sTime.Seconds = 0x0;
  sTime.DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
  sTime.StoreOperation = RTC_STOREOPERATION_RESET;
  if (HAL_RTC_SetTime(&hrtc, &sTime, RTC_FORMAT_BCD) != HAL_OK)
  {
    Error_Handler();
  }
  sDate.WeekDay = RTC_WEEKDAY_MONDAY;
  sDate.Month = RTC_MONTH_JANUARY;
  sDate.Date = 0x1;
  sDate.Year = 0x0;

  if (HAL_RTC_SetDate(&hrtc, &sDate, RTC_FORMAT_BCD) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN RTC_Init 2 */

  /* USER CODE END RTC_Init 2 */

}

/**
  * @brief TIM2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM2_Init(void)
{

  /* USER CODE BEGIN TIM2_Init 0 */

  /* USER CODE END TIM2_Init 0 */

  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_IC_InitTypeDef sConfigIC = {0};

  /* USER CODE BEGIN TIM2_Init 1 */

  /* USER CODE END TIM2_Init 1 */
  htim2.Instance = TIM2;
  htim2.Init.Prescaler = 99;
  htim2.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim2.Init.Period = 65535;
  htim2.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim2) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim2, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_IC_Init(&htim2) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim2, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigIC.ICPolarity = TIM_INPUTCHANNELPOLARITY_RISING;
  sConfigIC.ICSelection = TIM_ICSELECTION_DIRECTTI;
  sConfigIC.ICPrescaler = TIM_ICPSC_DIV1;
  sConfigIC.ICFilter = 0;
  if (HAL_TIM_IC_ConfigChannel(&htim2, &sConfigIC, TIM_CHANNEL_2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM2_Init 2 */

  /* USER CODE END TIM2_Init 2 */

}

/**
  * @brief TIM3 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM3_Init(void)
{

  /* USER CODE BEGIN TIM3_Init 0 */

  /* USER CODE END TIM3_Init 0 */

  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};

  /* USER CODE BEGIN TIM3_Init 1 */

  /* USER CODE END TIM3_Init 1 */
  htim3.Instance = TIM3;
  htim3.Init.Prescaler = 99;
  htim3.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim3.Init.Period = 999;
  htim3.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim3.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_PWM_Init(&htim3) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim3, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 500;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_PWM_ConfigChannel(&htim3, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM3_Init 2 */

  /* USER CODE END TIM3_Init 2 */
  HAL_TIM_MspPostInit(&htim3);

}

/**
  * Enable DMA controller clock
  */
static void MX_DMA_Init(void)
{

  /* DMA controller clock enable */
  __HAL_RCC_DMA1_CLK_ENABLE();

  /* DMA interrupt init */
  /* DMA1_Stream3_IRQn interrupt configuration */
  HAL_NVIC_SetPriority(DMA1_Stream3_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(DMA1_Stream3_IRQn);

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(TRIG_GPIO_Port, TRIG_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin : TRIG_Pin */
  GPIO_InitStruct.Pin = TRIG_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(TRIG_GPIO_Port, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */

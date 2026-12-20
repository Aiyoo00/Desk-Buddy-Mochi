#include "mochi_ai.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846f
#endif

#define NUM_FRAMES ((MODEL_MAX_SAMPLES - MODEL_FRAME_LEN) / MODEL_HOP_LEN + 1) /* 49 */

/* Buffer statis untuk menjaga penggunaan stack tetap minimal di STM32F411 */
static float s_fft_re[MODEL_N_FFT];
static float s_fft_im[MODEL_N_FFT];
static float s_power_spec[MODEL_N_FFT / 2 + 1];
static float s_mel_log[MODEL_N_MELS];
static float s_mfcc_frames[NUM_FRAMES][MODEL_N_MFCC];
static float s_features[MODEL_NUM_FEATURES];

/**
 * @brief In-place radix-2 Cooley-Tukey FFT ukuran N (harus pangkat 2, di sini 512).
 */
static void fft_radix2(float *re, float *im, int n)
{
    /* Bit-reversal permutation */
    int j = 0;
    for (int i = 1; i < n; i++) {
        int bit = n >> 1;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            float tr = re[i];
            float ti = im[i];
            re[i] = re[j];
            im[i] = im[j];
            re[j] = tr;
            im[j] = ti;
        }
    }

    /* Butterfly stages */
    for (int len = 2; len <= n; len <<= 1) {
        float ang = -2.0f * (float)M_PI / (float)len;
        float wlen_re = cosf(ang);
        float wlen_im = sinf(ang);
        int half = len >> 1;

        for (int i = 0; i < n; i += len) {
            float w_re = 1.0f;
            float w_im = 0.0f;
            for (int k = 0; k < half; k++) {
                int even = i + k;
                int odd = even + half;
                float u_re = re[even];
                float u_im = im[even];
                float v_re = re[odd] * w_re - im[odd] * w_im;
                float v_im = re[odd] * w_im + im[odd] * w_re;

                re[even] = u_re + v_re;
                im[even] = u_im + v_im;
                re[odd] = u_re - v_re;
                im[odd] = u_im - v_im;

                float next_w_re = w_re * wlen_re - w_im * wlen_im;
                w_im = w_re * wlen_im + w_im * wlen_re;
                w_re = next_w_re;
            }
        }
    }
}

/**
 * @brief Mengisi segmen rata-rata seperti np.array_split(n_rows, MODEL_N_SEGMENTS).
 */
static void pool_segments(const float *src, int n_rows, int stride, int is_diff, float *dst_feats)
{
    int q = n_rows / MODEL_N_SEGMENTS;
    int r = n_rows % MODEL_N_SEGMENTS;
    int row_start = 0;

    for (int seg = 0; seg < MODEL_N_SEGMENTS; seg++) {
        int seg_len = q + ((seg < r) ? 1 : 0);
        float *out = &dst_feats[seg * stride];

        for (int c = 0; c < stride; c++) {
            out[c] = 0.0f;
        }

        if (seg_len > 0) {
            for (int i = 0; i < seg_len; i++) {
                int idx = row_start + i;
                if (!is_diff) {
                    const float *row = &src[idx * stride];
                    for (int c = 0; c < stride; c++) {
                        out[c] += row[c];
                    }
                } else {
                    const float *row_cur = &src[idx * stride];
                    const float *row_nxt = &src[(idx + 1) * stride];
                    for (int c = 0; c < stride; c++) {
                        out[c] += (row_nxt[c] - row_cur[c]);
                    }
                }
            }
            float inv_len = 1.0f / (float)seg_len;
            for (int c = 0; c < stride; c++) {
                out[c] *= inv_len;
            }
        }
        row_start += seg_len;
    }
}

static void extract_mfcc_features(const int16_t *audio, uint32_t num_samples, float *out_features)
{
    uint32_t valid_len = (num_samples < MODEL_MAX_SAMPLES) ? num_samples : MODEL_MAX_SAMPLES;

    /* Pass 1: Hitung rata-rata DC dari sinyal */
    double sum = 0.0;
    for (uint32_t i = 0; i < valid_len; i++) {
        sum += (double)audio[i];
    }
    float mean = (float)(sum / (double)MODEL_MAX_SAMPLES);

    /* Pass 2: Cari nilai peak setelah DC removal & pre-emphasis */
    float prev_x = (valid_len > 0) ? ((float)audio[0] - mean) : -mean;
    float peak = fabsf(prev_x);
    for (uint32_t i = 1; i < MODEL_MAX_SAMPLES; i++) {
        float raw = (i < valid_len) ? (float)audio[i] : 0.0f;
        float cur_x = raw - mean;
        float pe = cur_x - MODEL_PRE_EMPHASIS * prev_x;
        float ap = fabsf(pe);
        if (ap > peak) {
            peak = ap;
        }
        prev_x = cur_x;
    }
    float inv_peak = (peak > 1e-6f) ? (1.0f / peak) : 1.0f;

    /* Pass 3: Ekstraksi MFCC per frame */
    for (int f = 0; f < NUM_FRAMES; f++) {
        int base = f * MODEL_HOP_LEN;

        for (int k = 0; k < MODEL_FRAME_LEN; k++) {
            int idx = base + k;
            float raw_cur = ((uint32_t)idx < valid_len) ? (float)audio[idx] : 0.0f;
            float x_cur = raw_cur - mean;
            float pe;
            if (idx == 0) {
                pe = x_cur;
            } else {
                float raw_prev = ((uint32_t)(idx - 1) < valid_len) ? (float)audio[idx - 1] : 0.0f;
                pe = x_cur - MODEL_PRE_EMPHASIS * (raw_prev - mean);
            }
            s_fft_re[k] = (pe * inv_peak) * MFCC_HAMMING_WIN[k];
            s_fft_im[k] = 0.0f;
        }
        for (int k = MODEL_FRAME_LEN; k < MODEL_N_FFT; k++) {
            s_fft_re[k] = 0.0f;
            s_fft_im[k] = 0.0f;
        }

        fft_radix2(s_fft_re, s_fft_im, MODEL_N_FFT);

        const float inv_nfft = 1.0f / (float)MODEL_N_FFT;
        const int spec_bins = MODEL_N_FFT / 2 + 1;
        for (int k = 0; k < spec_bins; k++) {
            float re = s_fft_re[k];
            float im = s_fft_im[k];
            s_power_spec[k] = inv_nfft * (re * re + im * im);
        }

        /* Sparse Mel filterbank + log */
        for (int m = 0; m < MODEL_N_MELS; m++) {
            int start_bin = MFCC_MEL_START_BIN[m];
            int len = MFCC_MEL_LEN[m];
            int offset = MFCC_MEL_OFFSET[m];
            float energy = 0.0f;
            for (int b = 0; b < len; b++) {
                energy += s_power_spec[start_bin + b] * MFCC_MEL_WEIGHTS[offset + b];
            }
            if (energy < MODEL_MEL_FLOOR) {
                energy = MODEL_MEL_FLOOR;
            }
            s_mel_log[m] = logf(energy);
        }

        /* DCT-II -> koefisien MFCC */
        for (int c = 0; c < MODEL_N_MFCC; c++) {
            float val = 0.0f;
            for (int m = 0; m < MODEL_N_MELS; m++) {
                val += s_mel_log[m] * MFCC_DCT_MAT[c][m];
            }
            s_mfcc_frames[f][c] = val;
        }
    }

    /* Statistik global (shift-invariant) & Cepstral Mean Normalization (CMN) */
    int half_feats = MODEL_N_SEGMENTS * MODEL_N_MFCC;
    int global_offset = 2 * half_feats;
    for (int c = 0; c < MODEL_N_MFCC; c++) {
        float sum_c = 0.0f;
        for (int f = 0; f < NUM_FRAMES; f++) {
            sum_c += s_mfcc_frames[f][c];
        }
        float mean_c = sum_c / (float)NUM_FRAMES;
        float var_c = 0.0f;
        for (int f = 0; f < NUM_FRAMES; f++) {
            float centered = s_mfcc_frames[f][c] - mean_c;
            s_mfcc_frames[f][c] = centered;
            var_c += centered * centered;
        }
        var_c /= (float)NUM_FRAMES;
        out_features[global_offset + c] = mean_c;
        out_features[global_offset + MODEL_N_MFCC + c] = sqrtf(var_c + 1e-12f);
    }

    /* Temporal pooling: 5 segmen CMN-MFCC statis + 5 segmen Delta-MFCC */
    pool_segments(&s_mfcc_frames[0][0], NUM_FRAMES, MODEL_N_MFCC, 0, &out_features[0]);
    pool_segments(&s_mfcc_frames[0][0], NUM_FRAMES - 1, MODEL_N_MFCC, 1, &out_features[half_feats]);
}

void MochiAI_ClassifyMasked(const int16_t *audio, uint32_t num_samples, uint32_t allowed_mask, MochiPrediction_t *out)
{
    extract_mfcc_features(audio, num_samples, s_features);

    int32_t best_idx = 0;
    float best_score = -1e30f;
    float second_score = -1e30f;
    uint8_t found = 0;

    for (int32_t c = 0; c < MODEL_NUM_CLASSES; c++) {
        if (allowed_mask != 0U && c < 32 && ((allowed_mask & (1UL << (uint32_t)c)) == 0U)) {
            continue;
        }
        float quad = 0.0f;
        for (int j = 0; j < MODEL_NUM_FEATURES; j++) {
            float diff = s_features[j] - MODEL_MEANS[c][j];
            quad += (diff * diff) * MODEL_INV_VARS[c][j];
        }
        float score = MODEL_CLASS_CONST[c] - 0.5f * quad;
        if (!found || score > best_score) {
            if (found) {
                second_score = best_score;
            }
            best_score = score;
            best_idx = c;
            found = 1;
        } else if (score > second_score) {
            second_score = score;
        }
    }

    if (second_score <= -1e29f) {
        second_score = best_score;
    }

    out->class_idx = best_idx;
    out->label = MODEL_LABELS[best_idx];
    out->best_score = best_score;
    out->second_score = second_score;
    out->margin = best_score - second_score;
}

void MochiAI_Classify(const int16_t *audio, uint32_t num_samples, MochiPrediction_t *out)
{
    MochiAI_ClassifyMasked(audio, num_samples, 0xFFFFFFFFU, out);
}

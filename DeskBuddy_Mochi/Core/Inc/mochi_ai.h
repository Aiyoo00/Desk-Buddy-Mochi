#ifndef MOCHI_AI_H
#define MOCHI_AI_H

#include <stdint.h>
#include "model_gnb.h"

typedef struct {
    int32_t class_idx;
    const char *label;
    float best_score;
    float second_score;
    float margin;
} MochiPrediction_t;

/**
 * @brief Mengekstrak fitur MFCC (CMN, Delta, & statistik global) dari buffer audio 16 kHz
 *        dan mengklasifikasikannya menggunakan Gaussian Naive Bayes pada seluruh kelas.
 */
void MochiAI_Classify(const int16_t *audio, uint32_t num_samples, MochiPrediction_t *out);

/**
 * @brief Klasifikasi Gaussian Naive Bayes dengan bitmask kelas yang diizinkan sesuai konteks
 *        state saat ini (allowed_mask == 0 atau 0xFFFFFFFFU mengizinkan seluruh kelas).
 */
void MochiAI_ClassifyMasked(const int16_t *audio, uint32_t num_samples, uint32_t allowed_mask, MochiPrediction_t *out);

#endif /* MOCHI_AI_H */

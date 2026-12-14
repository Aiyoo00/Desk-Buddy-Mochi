"""
Pelatihan, evaluasi (5-Fold CV, Leave-One-Out CV, Split 80/20),
serta ekspor parameter model Gaussian Naive Bayes ke file C header STM32.
"""

from __future__ import annotations

import os
import numpy as np

from mfcc_utils import (
    FMAX_HZ,
    FMIN_HZ,
    FRAME_LEN,
    HOP_LEN,
    MAX_SAMPLES,
    MEL_ENERGY_FLOOR,
    N_FFT,
    N_MELS,
    N_MFCC,
    N_SEGMENTS,
    NUM_FEATURES,
    PRE_EMPHASIS,
    SAMPLE_RATE,
    build_dct_matrix,
    build_hamming_window,
    build_mel_filterbank,
    extract_mfcc_features,
    load_wav_mono16,
)
from naive_bayes import GaussianNaiveBayes

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
DATASET_DIR = os.path.join(BASE_DIR, "dataset")
MODEL_NPZ_PATH = os.path.join(BASE_DIR, "model_gnb.npz")
REPORT_TXT_PATH = os.path.join(BASE_DIR, "evaluation_report.txt")
CM_CSV_PATH = os.path.join(BASE_DIR, "confusion_matrix.csv")
C_HEADER_PATH = os.path.abspath(
    os.path.join(BASE_DIR, "..", "DeskBuddy_Mochi", "Core", "Inc", "model_gnb.h")
)

VAR_SMOOTHING = 0.04
AUG_SHIFTS_SAMPLES = (-480, 480, -960, 960)  # +-30 ms & +-60 ms simulasi jitter pemicu
AUG_NOISE_STDS = (25.0, 50.0, 85.0)          # Simulasi noise ruangan INMP441


def shift_audio(audio: np.ndarray, shift_samples: int) -> np.ndarray:
    """Menggeser sinyal audio dengan redaman halus pada tepi untuk augmentasi waktu."""
    out = np.zeros_like(audio)
    if shift_samples > 0:
        out[shift_samples:] = audio[:-shift_samples]
        out[:shift_samples] = audio[:shift_samples] * 0.05
    elif shift_samples < 0:
        s = -shift_samples
        out[:-s] = audio[s:]
        out[-s:] = audio[-s:] * 0.05
    else:
        out[:] = audio
    return out


def build_augmented_bank(
    dataset_dir: str, classes: list[str]
) -> tuple[np.ndarray, np.ndarray]:
    """Menghasilkan bank fitur augmentasi terindeks per sampel asli (untuk fold latih saja)."""
    fbank = build_mel_filterbank()
    dct_mat = build_dct_matrix()
    window = build_hamming_window()
    rng = np.random.default_rng(42)

    aug_features, aug_src_idx = [], []
    src_idx = 0
    for cls_name in classes:
        cls_dir = os.path.join(dataset_dir, cls_name)
        for fname in sorted(os.listdir(cls_dir)):
            if not fname.endswith(".wav"):
                continue
            audio = load_wav_mono16(os.path.join(cls_dir, fname))
            for sh in AUG_SHIFTS_SAMPLES:
                feat = extract_mfcc_features(
                    shift_audio(audio, sh), fbank=fbank, dct_mat=dct_mat, window=window
                )
                aug_features.append(feat)
                aug_src_idx.append(src_idx)
            for n_std in AUG_NOISE_STDS:
                noisy = audio + rng.normal(0.0, n_std, size=len(audio))
                feat = extract_mfcc_features(
                    noisy, fbank=fbank, dct_mat=dct_mat, window=window
                )
                aug_features.append(feat)
                aug_src_idx.append(src_idx)
            src_idx += 1

    return np.asarray(aug_features, dtype=np.float64), np.asarray(aug_src_idx, dtype=np.int64)


def load_dataset(dataset_dir: str) -> tuple[list[str], np.ndarray, np.ndarray]:
    """Memuat seluruh WAV dari dataset_dir dan mengekstrak matriks fitur X dan label y."""
    classes = sorted(
        d for d in os.listdir(dataset_dir)
        if os.path.isdir(os.path.join(dataset_dir, d))
    )
    fbank = build_mel_filterbank()
    dct_mat = build_dct_matrix()
    window = build_hamming_window()

    features, labels = [], []
    for cls_idx, cls_name in enumerate(classes):
        cls_dir = os.path.join(dataset_dir, cls_name)
        for fname in sorted(os.listdir(cls_dir)):
            if not fname.endswith(".wav"):
                continue
            audio = load_wav_mono16(os.path.join(cls_dir, fname))
            feat = extract_mfcc_features(audio, fbank=fbank, dct_mat=dct_mat, window=window)
            features.append(feat)
            labels.append(cls_idx)

    return classes, np.asarray(features, dtype=np.float64), np.asarray(labels, dtype=np.int64)


def evaluate_stratified_kfold(
    X: np.ndarray,
    y: np.ndarray,
    aug_X: np.ndarray | None = None,
    aug_src_idx: np.ndarray | None = None,
    k: int = 5,
) -> tuple[float, np.ndarray]:
    """Stratified k-fold cross-validation (augmentasi hanya pada fold latih)."""
    preds = np.zeros_like(y)
    for fold in range(k):
        test_mask = np.zeros(len(y), dtype=bool)
        for c in np.unique(y):
            c_idx = np.where(y == c)[0]
            test_mask[c_idx[fold::k]] = True
        X_tr, y_tr = X[~test_mask], y[~test_mask]
        if aug_X is not None and aug_src_idx is not None:
            keep_aug = ~test_mask[aug_src_idx]
            X_tr = np.vstack((X_tr, aug_X[keep_aug]))
            y_tr = np.concatenate((y_tr, y[aug_src_idx[keep_aug]]))
        clf = GaussianNaiveBayes(var_smoothing=VAR_SMOOTHING).fit(X_tr, y_tr)
        preds[test_mask] = clf.predict(X[test_mask])
    return float(np.mean(preds == y)), preds


def evaluate_loo(
    X: np.ndarray,
    y: np.ndarray,
    aug_X: np.ndarray | None = None,
    aug_src_idx: np.ndarray | None = None,
) -> float:
    """Leave-One-Out cross-validation (augmentasi hanya pada sampel latih)."""
    preds = np.zeros_like(y)
    for i in range(len(y)):
        train_mask = np.ones(len(y), dtype=bool)
        train_mask[i] = False
        X_tr, y_tr = X[train_mask], y[train_mask]
        if aug_X is not None and aug_src_idx is not None:
            keep_aug = aug_src_idx != i
            X_tr = np.vstack((X_tr, aug_X[keep_aug]))
            y_tr = np.concatenate((y_tr, y[aug_src_idx[keep_aug]]))
        clf = GaussianNaiveBayes(var_smoothing=VAR_SMOOTHING).fit(X_tr, y_tr)
        preds[i] = clf.predict(X[i : i + 1])[0]
    return float(np.mean(preds == y))


def compute_confusion_matrix(y_true: np.ndarray, y_pred: np.ndarray, n_classes: int) -> np.ndarray:
    cm = np.zeros((n_classes, n_classes), dtype=np.int64)
    for t, p in zip(y_true, y_pred):
        cm[t, p] += 1
    return cm


def format_c_array_1d(name: str, arr: np.ndarray, c_type: str = "float", per_line: int = 8) -> str:
    vals = [f"{v:.8e}f" if c_type == "float" else str(int(v)) for v in arr.ravel()]
    lines = []
    for i in range(0, len(vals), per_line):
        lines.append("    " + ", ".join(vals[i : i + per_line]))
    body = ",\n".join(lines)
    return f"static const {c_type} {name}[{len(vals)}] = {{\n{body}\n}};\n"


def format_c_array_2d(name: str, arr: np.ndarray, per_line: int = 8) -> str:
    rows, cols = arr.shape
    row_strs = []
    for r in range(rows):
        vals = [f"{v:.8e}f" for v in arr[r]]
        chunks = [", ".join(vals[i : i + per_line]) for i in range(0, len(vals), per_line)]
        row_strs.append("    {\n        " + ",\n        ".join(chunks) + "\n    }")
    body = ",\n".join(row_strs)
    return f"static const float {name}[{rows}][{cols}] = {{\n{body}\n}};\n"


def export_c_header(
    out_path: str,
    classes: list[str],
    clf: GaussianNaiveBayes,
) -> None:
    """Mengekspor bobot Gaussian Naive Bayes & tabel konstanta MFCC ke file C header."""
    means = clf.means_.astype(np.float32)
    variances = clf.vars_.astype(np.float32)
    inv_vars = (1.0 / clf.vars_).astype(np.float32)
    log_priors = clf.log_priors_.astype(np.float32)
    # Konstanta kelas: log P(y=c) - 0.5 * sum_j(log(2 * pi * var_{c,j}))
    class_const = (
        clf.log_priors_ - 0.5 * np.sum(np.log(2.0 * np.pi * clf.vars_), axis=1)
    ).astype(np.float32)

    hamming = build_hamming_window().astype(np.float32)
    dct_mat = build_dct_matrix().astype(np.float32)
    fbank = build_mel_filterbank().astype(np.float32)

    # Kompresi sparse filterbank Mel agar hemat Flash di STM32
    mel_starts = np.zeros(N_MELS, dtype=np.int32)
    mel_lens = np.zeros(N_MELS, dtype=np.int32)
    mel_offsets = np.zeros(N_MELS, dtype=np.int32)
    mel_weights_list: list[float] = []
    for m in range(N_MELS):
        nz = np.nonzero(fbank[m] > 0.0)[0]
        mel_starts[m] = int(nz[0])
        mel_lens[m] = int(nz[-1] - nz[0] + 1)
        mel_offsets[m] = len(mel_weights_list)
        mel_weights_list.extend(fbank[m, nz[0] : nz[-1] + 1].tolist())
    mel_weights = np.asarray(mel_weights_list, dtype=np.float32)

    labels_c = ", ".join(f'"{lbl}"' for lbl in classes)

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("/* Auto-generated by Python/train_and_export.py - DO NOT EDIT MANUALLY */\n")
        f.write("#ifndef MODEL_GNB_H\n")
        f.write("#define MODEL_GNB_H\n\n")
        f.write("#include <stdint.h>\n\n")
        f.write(f"#define MODEL_NUM_CLASSES   {len(classes)}\n")
        f.write(f"#define MODEL_NUM_FEATURES  {NUM_FEATURES}\n")
        f.write(f"#define MODEL_SAMPLE_RATE   {SAMPLE_RATE}\n")
        f.write(f"#define MODEL_MAX_SAMPLES   {MAX_SAMPLES}\n")
        f.write(f"#define MODEL_PRE_EMPHASIS  {PRE_EMPHASIS:.2f}f\n")
        f.write(f"#define MODEL_N_FFT         {N_FFT}\n")
        f.write(f"#define MODEL_FRAME_LEN     {FRAME_LEN}\n")
        f.write(f"#define MODEL_HOP_LEN       {HOP_LEN}\n")
        f.write(f"#define MODEL_N_MELS        {N_MELS}\n")
        f.write(f"#define MODEL_N_MFCC        {N_MFCC}\n")
        f.write(f"#define MODEL_N_SEGMENTS    {N_SEGMENTS}\n")
        f.write(f"#define MODEL_FMIN_HZ       {FMIN_HZ:.1f}f\n")
        f.write(f"#define MODEL_FMAX_HZ       {FMAX_HZ:.1f}f\n")
        f.write(f"#define MODEL_MEL_FLOOR     {MEL_ENERGY_FLOOR:.2e}f\n\n")
        f.write(f"static const char * const MODEL_LABELS[MODEL_NUM_CLASSES] = {{\n    {labels_c}\n}};\n\n")
        f.write(format_c_array_1d("MODEL_LOG_PRIORS", log_priors, "float"))
        f.write("\n")
        f.write(format_c_array_1d("MODEL_CLASS_CONST", class_const, "float"))
        f.write("\n")
        f.write(format_c_array_2d("MODEL_MEANS", means))
        f.write("\n")
        f.write(format_c_array_2d("MODEL_VARS", variances))
        f.write("\n")
        f.write(format_c_array_2d("MODEL_INV_VARS", inv_vars))
        f.write("\n")
        f.write(format_c_array_1d("MFCC_HAMMING_WIN", hamming, "float"))
        f.write("\n")
        f.write(format_c_array_2d("MFCC_DCT_MAT", dct_mat))
        f.write("\n")
        f.write(format_c_array_1d("MFCC_MEL_START_BIN", mel_starts, "int32_t", per_line=13))
        f.write("\n")
        f.write(format_c_array_1d("MFCC_MEL_LEN", mel_lens, "int32_t", per_line=13))
        f.write("\n")
        f.write(format_c_array_1d("MFCC_MEL_OFFSET", mel_offsets, "int32_t", per_line=13))
        f.write("\n")
        f.write(format_c_array_1d("MFCC_MEL_WEIGHTS", mel_weights, "float"))
        f.write("\n#endif /* MODEL_GNB_H */\n")


def main() -> None:
    classes, X, y = load_dataset(DATASET_DIR)
    aug_X, aug_src_idx = build_augmented_bank(DATASET_DIR, classes)
    print(f"Dataset dimuat: {X.shape[0]} sampel asli (+{len(aug_X)} augmentasi latih), {X.shape[1]} fitur, {len(classes)} kelas")

    # 1. Stratified 5-Fold CV & LOO CV (evaluasi murni pada sampel asli)
    acc_5fold, preds_5fold = evaluate_stratified_kfold(X, y, aug_X=aug_X, aug_src_idx=aug_src_idx, k=5)
    acc_loo = evaluate_loo(X, y, aug_X=aug_X, aug_src_idx=aug_src_idx)

    print(f"Akurasi Stratified 5-Fold CV : {acc_5fold * 100:.2f}% ({int(acc_5fold * len(y))}/{len(y)})")
    print(f"Akurasi Leave-One-Out CV     : {acc_loo * 100:.2f}% ({int(acc_loo * len(y))}/{len(y)})")

    # 2. Ringkasan per kelas (Precision, Recall, F1) dari prediksi 5-Fold CV
    cm = compute_confusion_matrix(y, preds_5fold, len(classes))
    report_lines = [
        f"=== EVALUASI GAUSSIAN NAIVE BAYES (MFCC {NUM_FEATURES} FITUR + AUGMENTASI LATIH) ===",
        f"Dataset: {X.shape[0]} sampel, {X.shape[1]} fitur, {len(classes)} kelas",
        f"Akurasi Stratified 5-Fold CV : {acc_5fold * 100:.2f}% ({int(acc_5fold * len(y))}/{len(y)})",
        f"Akurasi Leave-One-Out CV     : {acc_loo * 100:.2f}% ({int(acc_loo * len(y))}/{len(y)})",
        "",
        "Evaluasi per kata (5-Fold CV):",
        f"{'Kata':<12} {'Benar':>6} {'Prec':>7} {'Rec':>7} {'F1':>7}",
    ]
    f1_scores = []
    for idx, cls_name in enumerate(classes):
        tp = cm[idx, idx]
        fp = np.sum(cm[:, idx]) - tp
        fn = np.sum(cm[idx, :]) - tp
        prec = tp / (tp + fp) if (tp + fp) > 0 else 0.0
        rec = tp / (tp + fn) if (tp + fn) > 0 else 0.0
        f1 = 2 * prec * rec / (prec + rec) if (prec + rec) > 0 else 0.0
        f1_scores.append(f1)
        report_lines.append(f"{cls_name:<12} {tp:>4}/{np.sum(cm[idx]):<2} {prec:>7.2f} {rec:>7.2f} {f1:>7.2f}")
    report_lines.append(f"\nMacro F1-Score (5-Fold CV): {np.mean(f1_scores):.4f}")

    # Tampilkan pasangan kata yang paling sering tertukar
    mistakes = []
    for t in range(len(classes)):
        for p in range(len(classes)):
            if t != p and cm[t, p] > 0:
                mistakes.append((cm[t, p], classes[t], classes[p]))
    mistakes.sort(reverse=True)
    if mistakes:
        report_lines.append("\nKesalahan prediksi terbanyak (5-Fold CV):")
        for count, actual, pred in mistakes[:10]:
            report_lines.append(f"  {actual} -> {pred}: {count}x")

    print("\n" + "\n".join(report_lines[3:]))

    # 3. Latih model final pada seluruh dataset + augmentasi & simpan
    X_full = np.vstack((X, aug_X))
    y_full = np.concatenate((y, y[aug_src_idx]))
    final_clf = GaussianNaiveBayes(var_smoothing=VAR_SMOOTHING).fit(X_full, y_full)
    train_acc = float(np.mean(final_clf.predict(X) == y))
    print(f"\nAkurasi training model final ({len(y)}/{len(y)} sampel asli): {train_acc * 100:.2f}%")
    report_lines.append(f"Akurasi training model final ({len(y)}/{len(y)} sampel asli): {train_acc * 100:.2f}%")

    with open(REPORT_TXT_PATH, "w", encoding="utf-8") as rf:
        rf.write("\n".join(report_lines) + "\n")

    with open(CM_CSV_PATH, "w", encoding="utf-8") as cf:
        cf.write("," + ",".join(classes) + "\n")
        for idx, cls_name in enumerate(classes):
            cf.write(cls_name + "," + ",".join(str(int(v)) for v in cm[idx]) + "\n")

    np.savez(
        MODEL_NPZ_PATH,
        classes=np.array(classes),
        means=final_clf.means_,
        vars=final_clf.vars_,
        log_priors=final_clf.log_priors_,
        var_smoothing=np.array([VAR_SMOOTHING]),
    )
    export_c_header(C_HEADER_PATH, classes, final_clf)

    header_kb = os.path.getsize(C_HEADER_PATH) / 1024.0
    print(f"Model Python disimpan : {MODEL_NPZ_PATH}")
    print(f"Header C STM32 diekspor: {C_HEADER_PATH} ({header_kb:.1f} KB file teks)")

    # 4. Verifikasi paritas float32 C vs float64 Python
    class_const = final_clf.log_priors_ - 0.5 * np.sum(np.log(2.0 * np.pi * final_clf.vars_), axis=1)
    inv_vars = 1.0 / final_clf.vars_
    c_scores = np.zeros((len(X), len(classes)), dtype=np.float32)
    X32 = X.astype(np.float32)
    means32 = final_clf.means_.astype(np.float32)
    inv_vars32 = inv_vars.astype(np.float32)
    cc32 = class_const.astype(np.float32)
    for c in range(len(classes)):
        diff = X32 - means32[c]
        c_scores[:, c] = cc32[c] - np.float32(0.5) * np.sum((diff * diff) * inv_vars32[c], axis=1)
    c_preds = np.argmax(c_scores, axis=1)
    parity = float(np.mean(c_preds == final_clf.predict(X)))
    print(f"Paritas prediksi float32 (STM32) vs float64 (Python): {parity * 100:.2f}%")


if __name__ == "__main__":
    main()

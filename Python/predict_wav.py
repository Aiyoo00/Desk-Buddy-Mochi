"""
Skrip uji prediksi file WAV menggunakan model Gaussian Naive Bayes hasil pelatihan.
Penggunaan:
    python Python/predict_wav.py Python/dataset/mochi/mochi_01.wav
"""

from __future__ import annotations

import os
import sys
import numpy as np

from mfcc_utils import extract_mfcc_features, load_wav_mono16
from naive_bayes import GaussianNaiveBayes

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
MODEL_NPZ_PATH = os.path.join(BASE_DIR, "model_gnb.npz")


def load_trained_model(npz_path: str = MODEL_NPZ_PATH) -> tuple[list[str], GaussianNaiveBayes]:
    data = np.load(npz_path, allow_pickle=False)
    classes = [str(c) for c in data["classes"]]
    clf = GaussianNaiveBayes(var_smoothing=float(data["var_smoothing"][0]))
    clf.classes_ = np.arange(len(classes))
    clf.means_ = data["means"]
    clf.vars_ = data["vars"]
    clf.log_priors_ = data["log_priors"]
    return classes, clf


def main() -> None:
    if len(sys.argv) < 2:
        print("Penggunaan: python Python/predict_wav.py <path_file.wav>")
        sys.exit(1)

    wav_path = sys.argv[1]
    classes, clf = load_trained_model()
    audio = load_wav_mono16(wav_path)
    feat = extract_mfcc_features(audio).reshape(1, -1)
    probs = clf.predict_proba(feat)[0]
    top_idx = np.argsort(probs)[::-1][:3]

    print(f"File: {wav_path}")
    for rank, idx in enumerate(top_idx, start=1):
        print(f"  #{rank}: {classes[idx]:<10} (prob={probs[idx] * 100:.2f}%)")


if __name__ == "__main__":
    main()

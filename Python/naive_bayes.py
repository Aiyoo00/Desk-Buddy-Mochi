"""
Implementasi Gaussian Naive Bayes dari nol (from scratch) menggunakan NumPy.
"""

from __future__ import annotations

import numpy as np


class GaussianNaiveBayes:
    """
    Klasifikator Gaussian Naive Bayes untuk fitur numerik kontinu (MFCC).

    Asumsi independensi bersyarat antar-fitur:
        P(y = c | x) proportional_to P(y = c) * prod_j N(x_j | mu_{c,j}, var_{c,j})
    """

    def __init__(self, var_smoothing: float = 0.05, uniform_priors: bool = True) -> None:
        self.var_smoothing = var_smoothing
        self.uniform_priors = uniform_priors
        self.classes_: np.ndarray | None = None
        self.means_: np.ndarray | None = None
        self.vars_: np.ndarray | None = None
        self.log_priors_: np.ndarray | None = None

    def fit(self, X: np.ndarray, y: np.ndarray) -> "GaussianNaiveBayes":
        X = np.asarray(X, dtype=np.float64)
        y = np.asarray(y)

        self.classes_ = np.unique(y)
        n_classes = len(self.classes_)
        n_features = X.shape[1]

        self.means_ = np.zeros((n_classes, n_features), dtype=np.float64)
        self.vars_ = np.zeros((n_classes, n_features), dtype=np.float64)
        self.log_priors_ = np.zeros(n_classes, dtype=np.float64)

        # Floor varians proporsional terhadap varians tiap fitur agar stabil secara numerik
        global_feat_var = np.var(X, axis=0)
        eps_vec = self.var_smoothing * np.maximum(global_feat_var, 1e-8)

        for idx, c in enumerate(self.classes_):
            X_c = X[y == c]
            self.means_[idx] = np.mean(X_c, axis=0)
            ddof = 1 if len(X_c) > 1 else 0
            self.vars_[idx] = np.var(X_c, axis=0, ddof=ddof) + eps_vec
            if self.uniform_priors:
                self.log_priors_[idx] = np.log(1.0 / n_classes)
            else:
                self.log_priors_[idx] = np.log(len(X_c) / len(X))

        return self

    def joint_log_likelihood(self, X: np.ndarray) -> np.ndarray:
        """Menghitung log P(y=c) + log P(x | y=c) untuk setiap kelas."""
        if self.classes_ is None or self.means_ is None or self.vars_ is None or self.log_priors_ is None:
            raise RuntimeError("Model belum dilatih. Panggil fit() terlebih dahulu.")

        X = np.asarray(X, dtype=np.float64)
        log_probs = np.zeros((X.shape[0], len(self.classes_)), dtype=np.float64)

        for idx in range(len(self.classes_)):
            mean = self.means_[idx]
            var = self.vars_[idx]
            log_det = np.sum(np.log(2.0 * np.pi * var))
            quad = np.sum(((X - mean) ** 2) / var, axis=1)
            log_probs[:, idx] = self.log_priors_[idx] - 0.5 * (log_det + quad)

        return log_probs

    def predict_proba(self, X: np.ndarray) -> np.ndarray:
        """Mengembalikan probabilitas posterior tiap kelas dengan log-sum-exp stabil."""
        jll = self.joint_log_likelihood(X)
        max_jll = np.max(jll, axis=1, keepdims=True)
        exp_shifted = np.exp(jll - max_jll)
        return exp_shifted / np.sum(exp_shifted, axis=1, keepdims=True)

    def predict(self, X: np.ndarray) -> np.ndarray:
        """Memprediksi indeks/label kelas dengan posterior tertinggi."""
        jll = self.joint_log_likelihood(X)
        return self.classes_[np.argmax(jll, axis=1)]

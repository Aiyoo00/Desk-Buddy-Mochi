"""
Ekstraksi fitur MFCC dari nol (from scratch) menggunakan NumPy.
Dirancang agar parameter dan perhitungannya identik dengan implementasi C di STM32F411.
"""

from __future__ import annotations

import wave
import numpy as np

SAMPLE_RATE = 16000
MAX_SAMPLES = 12800       # 0.8 detik @ 16 kHz (cukup mencakup ucapan kata & ringan di SRAM STM32)
PRE_EMPHASIS = 0.97
N_FFT = 512
FRAME_LEN = 512           # 32 ms @ 16 kHz
HOP_LEN = 256             # 16 ms @ 16 kHz (49 frame untuk 12.800 sampel)
N_MELS = 26
N_MFCC = 13
FMIN_HZ = 150.0           # Meredam dengung frekuensi rendah (< 150 Hz) dari INMP441
FMAX_HZ = 7600.0
MEL_ENERGY_FLOOR = 1e-5   # Mencegah ayunan log(mel) ekstrem akibat noise ruangan kecil
N_SEGMENTS = 5            # Membagi urutan frame menjadi 5 segmen waktu (awal -> akhir)
NUM_FEATURES = N_SEGMENTS * N_MFCC * 2 + N_MFCC * 2  # 130 segmen (CMN+Delta) + 26 global (mean+std) = 156 fitur


def load_wav_mono16(filepath: str) -> np.ndarray:
    """Membaca file WAV 16 kHz mono 16-bit PCM sebagai array float64."""
    with wave.open(filepath, "rb") as wf:
        if wf.getnchannels() != 1 or wf.getsampwidth() != 2 or wf.getframerate() != SAMPLE_RATE:
            raise ValueError(
                f"Format WAV tidak sesuai ({filepath}): "
                f"ch={wf.getnchannels()}, sw={wf.getsampwidth()}, sr={wf.getframerate()}"
            )
        raw = wf.readframes(wf.getnframes())
    return np.frombuffer(raw, dtype=np.int16).astype(np.float64)


def hz_to_mel(hz: float | np.ndarray) -> float | np.ndarray:
    return 2595.0 * np.log10(1.0 + hz / 700.0)


def mel_to_hz(mel: float | np.ndarray) -> float | np.ndarray:
    return 700.0 * (10.0 ** (mel / 2595.0) - 1.0)


def build_mel_filterbank(
    n_fft: int = N_FFT,
    sr: int = SAMPLE_RATE,
    n_mels: int = N_MELS,
    fmin: float = FMIN_HZ,
    fmax: float = FMAX_HZ,
) -> np.ndarray:
    """Membangun matriks filterbank segitiga skala Mel berukuran (n_mels, n_fft // 2 + 1)."""
    mel_points = np.linspace(hz_to_mel(fmin), hz_to_mel(fmax), n_mels + 2)
    hz_points = mel_to_hz(mel_points)
    bins = np.floor((n_fft + 1) * hz_points / sr).astype(int)

    fbank = np.zeros((n_mels, n_fft // 2 + 1), dtype=np.float64)
    for m in range(1, n_mels + 1):
        f_left, f_center, f_right = bins[m - 1], bins[m], bins[m + 1]
        if f_center > f_left:
            for k in range(f_left, f_center):
                fbank[m - 1, k] = (k - f_left) / (f_center - f_left)
        if f_right > f_center:
            for k in range(f_center, f_right):
                fbank[m - 1, k] = (f_right - k) / (f_right - f_center)
    return fbank


def build_dct_matrix(n_mfcc: int = N_MFCC, n_mels: int = N_MELS) -> np.ndarray:
    """Membangun matriks DCT-II ortonormal berukuran (n_mfcc, n_mels)."""
    n = np.arange(n_mels)[None, :]
    k = np.arange(n_mfcc)[:, None]
    dct = np.cos(np.pi / n_mels * (n + 0.5) * k)
    dct[0, :] *= np.sqrt(1.0 / n_mels)
    dct[1:, :] *= np.sqrt(2.0 / n_mels)
    return dct


def build_hamming_window(frame_len: int = FRAME_LEN) -> np.ndarray:
    """Jendela Hamming standar untuk mengurangi spectral leakage."""
    return np.hamming(frame_len).astype(np.float64)


def extract_mfcc_features(
    audio: np.ndarray,
    fbank: np.ndarray | None = None,
    dct_mat: np.ndarray | None = None,
    window: np.ndarray | None = None,
) -> np.ndarray:
    """
    Mengekstrak 156 fitur MFCC tahan-noise & pergeseran waktu dari sinyal audio 16 kHz.
    Pipeline:
      1. Potong/pad ke MAX_SAMPLES (12.800 sampel = 0,8 detik)
      2. Hapus DC offset & terapkan pre-emphasis (0.97)
      3. Normalisasi peak agar model tahan terhadap variasi jarak/volume bicara
      4. Framing (512 sampel, hop 256) + Hamming window + RFFT + Mel filterbank + log (floor 1e-5) + DCT-II
      5. Hitung global mean & std MFCC, terapkan CMN (kurangi mean per rekaman),
         lalu bagi 5 segmen waktu (rata-rata CMN-MFCC + Delta-MFCC) + gabung global mean & std
    """
    if fbank is None:
        fbank = build_mel_filterbank()
    if dct_mat is None:
        dct_mat = build_dct_matrix()
    if window is None:
        window = build_hamming_window()

    x = np.asarray(audio, dtype=np.float64)[:MAX_SAMPLES]
    if len(x) < MAX_SAMPLES:
        x = np.pad(x, (0, MAX_SAMPLES - len(x)))

    # 1. DC removal & pre-emphasis
    x = x - np.mean(x)
    x = np.append(x[0], x[1:] - PRE_EMPHASIS * x[:-1])

    # 2. Normalisasi amplitudo
    peak = np.max(np.abs(x))
    if peak > 1e-6:
        x = x / peak

    # 3. Framing & windowing
    n_frames = 1 + (len(x) - FRAME_LEN) // HOP_LEN
    frames = np.lib.stride_tricks.sliding_window_view(x, FRAME_LEN)[::HOP_LEN][:n_frames]
    frames = frames * window

    # 4. Power spectrum -> Mel energies -> Log -> DCT-II
    mag = np.abs(np.fft.rfft(frames, n=N_FFT))
    pow_spec = (1.0 / N_FFT) * (mag ** 2)
    mel_energy = np.maximum(np.dot(pow_spec, fbank.T), MEL_ENERGY_FLOOR)
    mfcc = np.dot(np.log(mel_energy), dct_mat.T)  # shape: (n_frames, N_MFCC)

    # 5. Statistik global (shift-invariant) & Cepstral Mean Normalization (CMN)
    global_mean = np.mean(mfcc, axis=0)
    global_std = np.sqrt(np.var(mfcc, axis=0) + 1e-12)
    mfcc_cmn = mfcc - global_mean[None, :]

    # 6. Temporal pooling per segmen (CMN-MFCC statis + Delta-MFCC) + fitur global
    splits = np.array_split(mfcc_cmn, N_SEGMENTS, axis=0)
    static_feats = [np.mean(seg, axis=0) for seg in splits]

    delta = np.diff(mfcc_cmn, axis=0)
    delta_splits = np.array_split(delta, N_SEGMENTS, axis=0)
    delta_feats = [np.mean(seg, axis=0) for seg in delta_splits]

    return np.concatenate(static_feats + delta_feats + [global_mean, global_std])

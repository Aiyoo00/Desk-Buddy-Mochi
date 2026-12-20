import argparse
from collections import deque
import os
import sys
import time
import wave
import serial
import serial.tools.list_ports
import numpy as np

COM_PORT = "COM6"  # Sesuaikan dengan port USB Serial STM32 di PC Anda
BAUD_RATE = 115200
SAMPLE_RATE = 16000
DURATION_SEC = 1.2
NUM_SAMPLES = int(SAMPLE_RATE * DURATION_SEC)
TRIGGER_THRESHOLD = 1050  # Samakan dengan VOICE_TRIGGER_THRES (AC peak) di STM32

WORDS = [
    "mochi", "jadwal", "jam", "fokus", "batal",
    "halo", "capek", "hibur",
    "nol", "satu", "dua", "tiga", "empat",
    "lima", "enam", "tujuh", "delapan", "sembilan",
    "ya", "ulang",
    "minum", "istirahat", "rapat", "belajar",
]
REPS_PER_WORD = 10

BASE_DIR = os.path.dirname(os.path.abspath(__file__))
DATASET_DIR = os.path.join(BASE_DIR, "dataset")


def open_serial_port(port: str, baud: int) -> serial.Serial:
    """Membuka port serial STM32 dengan pesan diagnostik yang jelas jika gagal."""
    try:
        ser = serial.Serial(port, baud, timeout=1)
        ser.reset_input_buffer()
        return ser
    except serial.SerialException as err:
        available = [f"{p.device} ({p.description})" for p in serial.tools.list_ports.comports()]
        print(f"\n[ERROR] Gagal membuka port {port}: {err}", file=sys.stderr)
        print("Kemungkinan penyebab:", file=sys.stderr)
        print("1. Port sedang dipakai aplikasi lain (tutup Serial Monitor STM32CubeIDE / PuTTY / terminal lain).", file=sys.stderr)
        print("2. Kabel USB STM32 belum terpasang atau nomor COM berubah.", file=sys.stderr)
        if available:
            print("Port COM yang terdeteksi saat ini:", ", ".join(available), file=sys.stderr)
        sys.exit(1)


def read_int16_chunk(ser: serial.Serial, num_bytes: int, leftover: bytearray) -> np.ndarray:
    """Membaca data serial dan memastikan ukuran byte selalu genap untuk konversi int16."""
    raw = ser.read(num_bytes)
    if not raw:
        return np.array([], dtype=np.int16)

    leftover.extend(raw)
    even_len = (len(leftover) // 2) * 2
    if even_len == 0:
        return np.array([], dtype=np.int16)

    chunk = np.frombuffer(leftover[:even_len], dtype=np.int16).copy()
    del leftover[:even_len]
    return chunk


def read_exact_samples(ser: serial.Serial, target_samples: int, leftover: bytearray) -> np.ndarray:
    """Membaca tepat target_samples sampel int16 dari serial sebelum batas timeout habis."""
    chunks = []
    collected = 0
    empty_reads = 0

    while collected < target_samples:
        needed_bytes = (target_samples - collected) * 2
        chunk = read_int16_chunk(ser, min(needed_bytes, 4096), leftover)
        if len(chunk) == 0:
            empty_reads += 1
            if empty_reads >= 3:
                raise TimeoutError("Stream audio dari STM32 terhenti di tengah perekaman.")
            continue
        empty_reads = 0
        chunks.append(chunk)
        collected += len(chunk)

    return np.concatenate(chunks)[:target_samples]


def main() -> None:
    parser = argparse.ArgumentParser(description="Perekam dataset suara Desk Buddy (INMP441)")
    parser.add_argument("--port", default=COM_PORT, help="Port serial STM32 (default: COM6)")
    parser.add_argument("--reps", type=int, default=REPS_PER_WORD, help="Jumlah sampel per kata (default: 10)")
    parser.add_argument("--words", nargs="+", default=WORDS, help="Daftar kata yang akan direkam")
    args = parser.parse_args()

    os.makedirs(DATASET_DIR, exist_ok=True)
    print("=== PEREKAM DATASET SUARA DESK BUDDY (INMP441) ===")
    print(f"Folder output: {DATASET_DIR}")
    print(f"Target kata ({len(args.words)}): {', '.join(args.words)} ({args.reps} sampel/kata)")

    with open_serial_port(args.port, BAUD_RATE) as ser:
        ser.write(b"R\n")
        time.sleep(0.08)
        leftover = bytearray()
        try:
            for word in args.words:
                word_dir = os.path.join(DATASET_DIR, word)
                os.makedirs(word_dir, exist_ok=True)

                for idx in range(1, args.reps + 1):
                    filepath = os.path.join(word_dir, f"{word}_{idx:02d}.wav")
                    if os.path.exists(filepath):
                        continue

                    while True:
                        input(f"\nTekan ENTER lalu ucapkan '{word.upper()}' ({idx}/{args.reps})...")
                        # Tunggu 180 ms agar suara ketukan tombol ENTER tidak memicu rekaman
                        time.sleep(0.18)
                        ser.reset_input_buffer()
                        leftover.clear()
                        print("Mendengarkan...")

                        # Tunggu onset suara AC-coupled dengan pre-roll 4 blok (40 ms total) & konfirmasi 2 blok
                        empty_reads = 0
                        preroll = deque(maxlen=4)
                        trigger_pending = False
                        pre_buffer = np.array([], dtype=np.int16)

                        while True:
                            chunk = read_int16_chunk(ser, 256, leftover)
                            if len(chunk) == 0:
                                empty_reads += 1
                                if empty_reads == 3:
                                    print("  [Menunggu data audio dari STM32... Pastikan firmware sudah berjalan & USB terhubung]")
                                continue
                            empty_reads = 0

                            chunk_f = chunk.astype(np.float64)
                            ac_peak = float(np.max(np.abs(chunk_f - np.mean(chunk_f))))

                            if trigger_pending:
                                if ac_peak > (TRIGGER_THRESHOLD * 0.5):
                                    blocks = list(preroll) + [chunk]
                                    pre_buffer = np.concatenate(blocks)
                                    break
                                trigger_pending = False
                            elif ac_peak > TRIGGER_THRESHOLD:
                                trigger_pending = True

                            preroll.append(chunk)

                        # Rekam sisa durasi hingga genap NUM_SAMPLES
                        remaining = max(0, NUM_SAMPLES - len(pre_buffer))
                        try:
                            rest_chunk = read_exact_samples(ser, remaining, leftover) if remaining > 0 else np.array([], dtype=np.int16)
                        except TimeoutError as err:
                            print(f"  [PERINGATAN] {err} Silakan ulangi sampel ini.")
                            continue

                        audio = np.concatenate((pre_buffer, rest_chunk))[:NUM_SAMPLES]
                        audio_ac = audio[:12800].astype(np.float64)
                        audio_ac = audio_ac - np.mean(audio_ac)
                        rms_val = float(np.sqrt(np.mean(audio_ac ** 2)))
                        if rms_val < 160.0:
                            print(f"  [PERINGATAN] Suara terlalu pelan/hanya klik (rms={rms_val:.0f}). Ulangi sampel ini.")
                            continue
                        break

                    with wave.open(filepath, "wb") as wf:
                        wf.setnchannels(1)
                        wf.setsampwidth(2)
                        wf.setframerate(SAMPLE_RATE)
                        wf.writeframes(audio.tobytes())

                    peak = int(np.max(np.abs(audio.astype(np.int32))))
                    print(f"Tersimpan: {filepath} (peak={peak}, rms={rms_val:.0f})")
        except KeyboardInterrupt:
            print("\nPerekaman dihentikan oleh pengguna. Sampel yang sudah tersimpan tetap aman.")
            return
        finally:
            try:
                ser.write(b"I\n")
            except serial.SerialException:
                pass

    total_samples = len(args.words) * args.reps
    print(f"\nSeluruh {total_samples} sampel dataset selesai direkam!")


if __name__ == "__main__":
    main()

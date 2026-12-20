# Desk Buddy Mochi — Edge AI Companion (STM32F411CEU6)

**Desk Buddy Mochi** adalah teman meja interaktif (*Edge AI desk companion*) bergaya robot Dasai Mochi berbasis mikrokontroler **STM32F411CEU6 (Black Pill)**. Seluruh proses ekstraksi ciri audio (**MFCC**) dan klasifikasi suara (**Gaussian Naïve Bayes**) ditulis dan dilatih **100% *from scratch*** di Python (hanya menggunakan `numpy`) lalu dijalankan **100% offline** di STM32 tanpa koneksi internet maupun server eksternal.

Proyek ini dibuat untuk memenuhi **Tugas Besar Kecerdasan Buatan** (jalur Pengenalan Pola berbasis Pembelajaran Mesin).

---

## Fitur Utama

- **Pengenalan Perintah Suara Offline (24 Kosakata, 156 Fitur MFCC):** Menangkap audio 16 kHz dari mikrofon I2S **INMP441** selama 0,8 detik (`12.800` sampel) dengan *pre-roll ring buffer* `4` blok (`40 ms`), konfirmasi *onset* `2` blok anti-klik, deteksi energi minimum, auto-recovery I2S DMA (`I2S2_RestartDMA`), serta **Context-Aware GNB Masking** (`MochiAI_ClassifyMasked`) langsung di Cortex-M4F.
- **Layar OLED Minimalis & Animasi Idle Acak (128×64):** Menampilkan **11 ekspresi wajah** (*Normal, Blink, Wink, Happy, Excited, Sleepy, Focus, Listen, Alarm, Curious, Cozy*) bergaya minimalis, lirikan mata acak, kedipan ganda non-blocking, variasi ekspresi *idle* acak ala Dasai Mochi, *blush*, mulut mungil, efek kilau, Zzz animasi, bar level suara saat mendengarkan, serta *bubble text* interaktif.
- **Efek Suara Buzzer Variatif & Lucu:** 12 kategori SFX (*Startup, Happy, Excited, Wink, Comfort, Sleepy, Focus, Confirm, Cancel, Curious, Alarm, Celebrate*) dengan modulasi sapuan frekuensi (*chirp/slide*) dan rotasi variasi nada via PWM `TIM3`.
- **Deteksi Kehadiran & Lambaian Tangan (HC-SR04):**
  - Menyapa otomatis ketika pengguna kembali ke meja (`< 75 cm`).
  - Merespons lambaian tangan singkat (`< 22 cm`).
  - Mengingatkan postur/jarak mata bila terlalu dekat dalam waktu lama (`< 13 cm`).
  - Masuk ke mode tidur (*Sleepy*) ketika meja kosong dalam durasi tertentu (`>= 95 cm`).
- **Mode Fokus & Penjadwalan Kontekstual Offline:** Mendukung timer Pomodoro 25 menit (`fokus`), pembacaan jam (`jam`), serta penyimpanan hingga **10 jadwal pengingat kontekstual** (**Minum Air**, **Istirahat**, **Rapat**, **Belajar**) ke **Flash Internal (Sector 7, `0x08060000`)** menggunakan **RTC Internal** STM32 dengan proteksi *Backup Register* (`RTC_BKP_DR0`), kalibrasi prescaler LSI (`SynchPrediv = 249`), dan sinkronisasi otomatis waktu global (**NTP**) setiap kali Mochi dinyalakan melalui `Python/sync_rtc.py --watch`.

---

## Prototipe Perangkat Keras

| Rangkaian Perkabelan | Prototipe Aktif (OLED Mochi Menyala) |
| :---: | :---: |
| ![Rangkaian Desk Buddy Mochi](Photo/Deskbud2.jpeg) | ![Desk Buddy Mochi Aktif](Photo/Deskbud1.jpeg) |

---

## Spesifikasi Hardware & Pinout

Mikrokontroler: **STM32F411CEU6 Black Pill** (`SYSCLK = 96 MHz`, `USB = 48 MHz`, Flash `512 KB`, SRAM `128 KB`).

| Komponen | Antarmuka / Timer | Pin STM32 | Keterangan |
| :--- | :--- | :--- | :--- |
| **Mikrofon INMP441** | `I2S2` (SPI2 RX + DMA1 Stream 3) | `PB12` (WS), `PB13` (CK), `PB15` (SD) | Mode 24-bit @ 16 kHz, pin `L/R` ke `GND` (kanal kiri) |
| **OLED 0.96" SSD1306** | `I2C1` (400 kHz, addr `0x3C`) | `PB6` (SCL), `PB7` (SDA) | Layar ekspresi wajah minimalis & *bubble text* 128×64 |
| **Sensor Ultrasonik HC-SR04** | GPIO Output + `TIM2_CH2` IC | `PA0` (TRIG), `PA1` (ECHO) | `TIM2` Prescaler 99 (`960 kHz`), pengukuran non-blocking |
| **Passive Buzzer** | `TIM3_CH1` PWM | `PA6` | Timer `960 kHz` untuk nada dan efek sapuan (*chirp*) |
| **USB Virtual COM Port** | USB OTG FS (CDC) | `PA11` (DM), `PA12` (DP) | Streaming dataset `.wav`, log AI, & sinkronisasi jam NTP |

> **Catatan RTC:** Waktu dijaga oleh **RTC Internal STM32** (clock `LSI` dengan kalibrasi `SynchPrediv = 249` & *Backup Register* `RTC_BKP_DR0`) yang meminta sinkronisasi otomatis (`[MOCHI] REQ_TIME`) ke waktu global **NTP** saat terhubung ke PC via `Python/sync_rtc.py`.

---

## Arsitektur AI (*From Scratch*)

Seluruh pipeline AI ditulis dari nol tanpa library ML/audio eksternal (`scikit-learn`, `librosa`, dll.):

1. **Pra-pemrosesan & Ekstraksi Fitur MFCC (`Python/mfcc_utils.py` & `Core/Src/mochi_ai.c`):**
   - Panjang sinyal: `12.800` sampel (`0,8` detik @ `16 kHz`)
   - *DC removal*, filter *pre-emphasis* (`0.97`), dan normalisasi puncak (*peak normalization*)
   - *Framing* & Hamming Window: `FRAME_LEN = 512`, `HOP_LEN = 256` (`49` frame)
   - Radix-2 FFT `512`-titik → Power Spectrum → `26` Mel Filterbank (`150 Hz – 7600 Hz`) → Log (`MEL_ENERGY_FLOOR = 1e-5`) → DCT-II (`13` koefisien MFCC)
   - **Cepstral Mean Normalization (CMN)** per rekaman + ekstraksi **26 fitur statistik global *shift-invariant*** (`13` global mean + `13` global std)
   - *Temporal Pooling* `5` segmen waktu (`5 × (13 CMN-MFCC + 13 Delta) + 26 global = 156` fitur)
2. **Klasifikasi Gaussian Naïve Bayes (`Python/naive_bayes.py`):**
   - Menghitung $\mu_{c,j}$, varians sampel tak-bias (`ddof=1`) + *variance smoothing* proporsional (`var_smoothing = 0.04`), serta *uniform log-priors* $\log(1/C)$
   - Pelatihan diperkuat dengan **augmentasi khusus fold latih** (pergeseran waktu `±30 ms`, `±60 ms` dan simulasi noise ruangan `std = 25, 50, 85`; evaluasi CV tetap murni pada sampel asli)
   - Parameter model beserta tabel konstanta MFCC diekspor otomatis ke `DeskBuddy_Mochi/Core/Inc/model_gnb.h` (`float32` dengan pre-komputasi `MODEL_INV_VARS` & `MODEL_CLASS_CONST`)
   - Di STM32, **Context-Aware GNB Masking** (`MochiAI_ClassifyMasked`) membatasi kandidat kelas sesuai *state* aktif (mode normal, konfirmasi, digit jam `HHMM` *position-aware*, dan pilih kegiatan) tanpa mengubah formula GNB.

---

## Hasil Evaluasi Model (350 Sampel Asli, 24 Kelas)

Hasil resmi dari `Python/train_and_export.py` (tersimpan di `Python/evaluation_report.txt` & `Python/confusion_matrix.csv`):

| Metrik Evaluasi | Hasil |
| :--- | :--- |
| **Dataset Asli** | 350 sampel (24 kata: 10–20 sampel/kata), 156 fitur (+2.450 augmentasi khusus fold latih) |
| **Stratified 5-Fold Cross-Validation (24 Kelas Penuh)** | **87.43%** (`306/350`) |
| **Leave-One-Out Cross-Validation (24 Kelas Penuh)** | **88.86%** (`311/350`) |
| **Macro F1-Score (5-Fold CV)** | **0.8754** |
| **Akurasi Training Final (350/350 Sampel Asli)** | **92.86%** |
| **Paritas Prediksi `float32` (STM32) vs `float64` (Python)** | **100.00%** |
| **Context-Aware GNB — Mode Normal (8 Perintah Utama, 5-Fold)** | **97.00%** |
| **Context-Aware GNB — Konfirmasi (`ya`/`ulang`/`batal`, 5-Fold)** | **97.50%** |
| **Context-Aware GNB — Pilih Kegiatan Jadwal (5-Fold)** | **90.48%** |

Kata dengan skor `F1 >= 0.95` pada 5-Fold CV (24 kelas penuh): `halo` (`1.00`), `hibur` (`1.00`), `nol` (`1.00`), `minum` (`0.98`), `istirahat` (`0.95`).

---

## Struktur Direktori

```text
Mochi/
├── README.md
├── .gitignore
├── Photo/                       # Foto dokumentasi rangkaian (Deskbud2.jpeg) & prototipe aktif (Deskbud1.jpeg)
├── Python/
│   ├── dataset/                 # Kosong di repo demi privasi suara (rekam sendiri via record_dataset.py)
│   ├── requirements.txt         # Dependensi Python (numpy, pyserial)
│   ├── record_dataset.py        # Rekam sampel suara via USB CDC STM32 (pre-roll + anti-klik)
│   ├── mfcc_utils.py            # Ekstraksi MFCC 156 fitur from scratch (NumPy)
│   ├── naive_bayes.py           # Kelas GaussianNaiveBayes from scratch (NumPy)
│   ├── train_and_export.py      # Pelatihan, augmentasi fold latih, 5-Fold/LOO CV, & ekspor model_gnb.h
│   ├── predict_wav.py           # Uji prediksi satu file .wav di PC
│   ├── sync_rtc.py              # Sinkronisasi otomatis RTC STM32 ke waktu global NTP & monitor log AI
│   ├── model_gnb.npz            # Bobot model terlatih format NumPy
│   ├── evaluation_report.txt    # Ringkasan evaluasi per kata & metrik CV
│   └── confusion_matrix.csv     # Matriks konfusi 24×24 (5-Fold CV)
└── DeskBuddy_Mochi/             # Proyek STM32CubeIDE
    ├── DeskBuddy_Mochi.ioc      # Konfigurasi CubeMX (clock, pin, DMA, USB)
    ├── STM32F411CEUX_FLASH.ld   # Linker script (Flash 512K, RAM 128K, Stack 4K)
    ├── Core/
    │   ├── Inc/
    │   │   ├── model_gnb.h      # Header parameter GNB + tabel MFCC (auto-generated)
    │   │   ├── mochi_ai.h       # API inferensi MFCC + Context-Aware GNB di STM32
    │   │   ├── mochi_oled.h     # Driver & 11 ekspresi minimalis OLED SSD1306
    │   │   └── mochi_sound.h    # Pustaka 12 SFX PWM buzzer
    │   └── Src/
    │       ├── main.c           # Logika utama, DMA I2S + auto-recovery, HC-SR04, RTC, Flash, UI
    │       ├── mochi_ai.c       # Implementasi C FFT, Mel filterbank, CMN, DCT, & Masked GNB
    │       ├── mochi_oled.c     # Renderer ekspresi minimalis, mata, mulut, font 5×7, & bubble
    │       └── mochi_sound.c    # Generator nada & sapuan frekuensi (chirp)
    └── USB_DEVICE/App/
        └── usbd_cdc_if.c        # Antarmuka USB CDC (RX perintah & TX stream/log)
```

---

## Panduan Penggunaan

### 1. Menyiapkan Lingkungan Python

```powershell
python -m venv .venv
.venv\Scripts\activate
pip install -r Python/requirements.txt
```

### 2. Merekam Dataset Suara Anda Sendiri (Wajib untuk Retraining)

> **Catatan Privasi:** Seluruh file rekaman audio (`.wav`) suara penulis **tidak disertakan** di repositori GitHub ini demi menjaga privasi suara. Karena model bersifat *speaker-dependent*, Anda dianjurkan merekam dataset menggunakan suara Anda sendiri agar akurasi pengenalan optimal (berkas `.wav` lokal otomatis diabaikan oleh `.gitignore`).

Pastikan STM32 terhubung via USB (sesuaikan `--port`, default `COM6`) dan Serial Monitor lain ditutup:

```powershell
# Rekam seluruh 24 kosakata sekaligus (disarankan 10–20 sampel per kata)
.venv\Scripts\python.exe Python/record_dataset.py --port COM6 --reps 15

# Atau rekam sebagian kosakata tertentu
.venv\Scripts\python.exe Python/record_dataset.py --port COM6 --words minum istirahat rapat belajar --reps 20
```

Skrip otomatis mengirim perintah `'R'` (stream PCM 16 kHz), memberi jeda setelah tombol Enter ditekan, merekam dengan *pre-roll* dan konfirmasi 2 blok yang selaras dengan STM32, lalu mengembalikan mode AI (`'I'`) saat selesai.

### 3. Melatih & Mengekspor Model ke STM32

Setelah dataset suara Anda terkumpul di `Python/dataset/`, jalankan:

```powershell
.venv\Scripts\python.exe Python/train_and_export.py
```

Skrip ini akan:
- Mengevaluasi model menggunakan Stratified 5-Fold CV & LOO CV (augmentasi hanya di fold latih).
- Menyimpan `Python/model_gnb.npz`, `Python/evaluation_report.txt`, dan `Python/confusion_matrix.csv`.
- Menghasilkan ulang `DeskBuddy_Mochi/Core/Inc/model_gnb.h` dan memverifikasi paritas `float32` vs `float64`.

Untuk menguji prediksi pada satu file `.wav` hasil rekaman Anda di PC:

```powershell
.venv\Scripts\python.exe Python/predict_wav.py Python/dataset/minum/minum_01.wav
```

### 4. Build & Flash Firmware STM32

1. Buka folder `DeskBuddy_Mochi` di **STM32CubeIDE**.
2. Klik kanan proyek → **Refresh** (`F5`), lakukan **Project → Clean**, lalu **Build** (`Ctrl+B`).
3. Lakukan **Run / Debug** ke board STM32F411CEU6 via ST-Link.

### 5. Sinkronisasi Otomatis Jam Global (NTP) & Monitor Log Serial

```powershell
# Sinkron NTP (WIB/UTC+7) + pantau log AI + auto-resync saat Mochi reset
.venv\Scripts\python.exe Python/sync_rtc.py

# Mode siaga: otomatis sinkron NTP setiap kali Mochi dinyalakan/dicolok USB
.venv\Scripts\python.exe Python/sync_rtc.py --watch

# Sinkron cepat 1x lalu keluar
.venv\Scripts\python.exe Python/sync_rtc.py --no-monitor
```

---

## Daftar Kosakata & Perintah Suara (24 Kata)

| Kata | Fungsi di Desk Buddy Mochi |
| :--- | :--- |
| `mochi` | Memanggil Mochi (ekspresi *Excited/Wink* + sapaan interaktif) |
| `halo` | Menyapa Mochi (ekspresi *Happy/Wink* + balasan ramah) |
| `hibur` | Mochi memberi semangat dengan animasi & suara ceria |
| `capek` | Mochi menenangkan dan mengingatkan untuk istirahat |
| `fokus` | Mengaktifkan timer fokus 25 menit (`FOKUS MM:SS`) |
| `jam` | Menampilkan jam RTC saat ini pada OLED |
| `jadwal` | Menampilkan jadwal & label kegiatannya; lanjut `ya` untuk tambah (`HHMM` + pilih kegiatan) atau `ulang` untuk hapus semua jadwal Flash |
| `batal` | Membatalkan mode fokus, alarm, atau input jadwal yang sedang aktif |
| `ya` / `ulang` | Konfirmasi (`ya`) atau mengulang/menghapus (`ulang`) saat mengisi jadwal |
| `nol` – `sembilan` | Input 4 digit jam jadwal (`HHMM`, contoh: `0`, `8`, `3`, `0` untuk `08:30`) |
| `minum`, `istirahat`, `rapat`, `belajar` | Pilihan label pengingat kontekstual saat menyimpan jadwal (juga mendukung angka `satu`–`empat` sebagai pintasan) |

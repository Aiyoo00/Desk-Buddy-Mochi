# Dataset Audio Desk Buddy Mochi

Demi menjaga **privasi suara penulis**, seluruh berkas rekaman audio asli (`.wav`) **tidak disertakan** di repositori GitHub ini.

Karena model *Gaussian Naïve Bayes* bersifat *speaker-dependent* (menyesuaikan karakteristik suara penutur), Anda sangat disarankan untuk **merekam dataset suara Anda sendiri** langsung menggunakan mikrofon INMP441 pada papan STM32 agar pengenalan perintah bekerja akurat dengan suara Anda.

## Cara Merekam Dataset Suara Sendiri

1. Pastikan STM32F411CEU6 sudah ter-flash firmware proyek ini dan terhubung ke PC via USB (tutup Serial Monitor lain).
2. Jalankan perintah berikut dari direktori root proyek (sesuaikan `--port` dengan port COM STM32 di PC Anda):

```powershell
# Merekam seluruh 24 kosakata (10–20 sampel per kata)
.venv\Scripts\python.exe Python/record_dataset.py --port COM6 --reps 15
```

3. Atau rekam kata tertentu saja terlebih dahulu:

```powershell
.venv\Scripts\python.exe Python/record_dataset.py --port COM6 --words mochi halo jadwal ya ulang batal --reps 15
```

4. Setelah selesai merekam, latih ulang model dan ekspor bobot baru ke STM32:

```powershell
.venv\Scripts\python.exe Python/train_and_export.py
```

5. Lakukan **Refresh (`F5`) → Build → Flash** di **STM32CubeIDE** agar `DeskBuddy_Mochi/Core/Inc/model_gnb.h` terbaru terpasang ke board.

> **Catatan:** Berkas `.wav` di dalam folder ini otomatis diabaikan oleh `.gitignore` sehingga rekaman suara pribadi Anda tidak akan terunggah ke GitHub secara tidak sengaja.

"""
Utilitas sinkronisasi otomatis jam RTC internal STM32 dengan waktu global (NTP)
serta memantau log inferensi Edge AI Mochi melalui USB CDC (COM6).

Penggunaan:
    python Python/sync_rtc.py                 # sinkron NTP + monitor + auto-resync saat Mochi menyala ulang
    python Python/sync_rtc.py --watch         # mode siaga: otomatis sinkron setiap kali Mochi dinyalakan/dicolok USB
    python Python/sync_rtc.py --no-monitor    # sinkron 1x dengan NTP lalu keluar
    python Python/sync_rtc.py --port COM6 --tz 7
"""

from __future__ import annotations

import argparse
import datetime
import socket
import struct
import sys
import time
import serial
import serial.tools.list_ports

COM_PORT = "COM6"
BAUD_RATE = 115200
DEFAULT_TZ_HOURS = 7.0  # WIB (UTC+7)
NTP_SERVERS = ("time.google.com", "pool.ntp.org", "time.cloudflare.com")
NTP_DELTA = 2208988800  # Selisih epoch 1900-01-01 ke 1970-01-01 (detik)
PERIODIC_RESYNC_SEC = 900.0  # Sinkron ulang tiap 15 menit saat terhubung


def fetch_ntp_utc(timeout: float = 2.0) -> tuple[datetime.datetime, str] | None:
    """Mengambil waktu UTC global dari server NTP via UDP port 123 (tanpa library eksternal)."""
    packet = b"\x1b" + 47 * b"\x00"
    for host in NTP_SERVERS:
        try:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
                sock.settimeout(timeout)
                sock.sendto(packet, (host, 123))
                data, _ = sock.recvfrom(1024)
            if len(data) >= 48:
                sec, frac = struct.unpack("!II", data[40:48])
                unix_ts = (sec - NTP_DELTA) + (frac / float(1 << 32))
                utc_dt = datetime.datetime.fromtimestamp(unix_ts, tz=datetime.timezone.utc)
                return utc_dt, host
        except OSError:
            continue
    return None


def get_global_local_time(tz_hours: float) -> tuple[datetime.datetime, str]:
    """Mengembalikan waktu lokal dari NTP global (atau fallback jam PC bila offline)."""
    tz = datetime.timezone(datetime.timedelta(hours=tz_hours))
    ntp = fetch_ntp_utc()
    if ntp is not None:
        utc_dt, host = ntp
        return utc_dt.astimezone(tz), f"NTP ({host})"
    return datetime.datetime.now(tz), "Jam Lokal PC (offline fallback)"


def send_time_sync(ser: serial.Serial, tz_hours: float, port: str) -> None:
    """Mengirim mode AI ('I') dan perintah waktu global ('T HH MM SS') ke STM32."""
    now, source = get_global_local_time(tz_hours)
    ser.write(b"I\n")
    time.sleep(0.08)
    cmd = f"T {now.hour} {now.minute} {now.second}\n".encode("ascii")
    ser.write(cmd)
    ser.flush()
    tz_sign = "+" if tz_hours >= 0 else ""
    print(f"[SYNC] Jam RTC Mochi -> {now:%H:%M:%S} (UTC{tz_sign}{tz_hours:g}) via {port} | Sumber: {source}")


def port_exists(port: str) -> bool:
    return any(p.device.upper() == port.upper() for p in serial.tools.list_ports.comports())


def run_session(port: str, tz_hours: float, monitor: bool, watch: bool) -> None:
    while True:
        if not port_exists(port):
            if not watch:
                ports = [f"{p.device} ({p.description})" for p in serial.tools.list_ports.comports()]
                print(f"[ERROR] Port {port} tidak terdeteksi.", file=sys.stderr)
                if ports:
                    print("Port tersedia:", ", ".join(ports), file=sys.stderr)
                sys.exit(1)
            time.sleep(1.0)
            continue

        try:
            ser = serial.Serial(port, BAUD_RATE, timeout=0.5)
        except serial.SerialException as err:
            if not watch:
                print(f"[ERROR] Gagal membuka {port}: {err}", file=sys.stderr)
                sys.exit(1)
            time.sleep(1.5)
            continue

        with ser:
            time.sleep(0.25)  # Beri jeda USB CDC siap setelah board menyala
            send_time_sync(ser, tz_hours, port)
            last_sync = time.monotonic()

            if not monitor and not watch:
                return

            if watch:
                print(f"[WATCH] Terhubung ke {port}. Otomatis sinkron ulang setiap Mochi dinyalakan/reset (Ctrl+C berhenti)...")
            else:
                print("Memantau log Edge AI Mochi & auto-resync saat reset (tekan Ctrl+C untuk berhenti)...")

            while True:
                try:
                    line = ser.readline()
                except serial.SerialException:
                    print(f"[INFO] Koneksi {port} terputus (Mochi mati/cabut USB). Menunggu nyala kembali...")
                    if not watch:
                        return
                    break

                if line:
                    text = line.decode("utf-8", errors="replace").rstrip()
                    if text:
                        if "[MOCHI] REQ_TIME" in text:
                            send_time_sync(ser, tz_hours, port)
                            last_sync = time.monotonic()
                        elif not watch:
                            print(text)

                if time.monotonic() - last_sync >= PERIODIC_RESYNC_SEC:
                    send_time_sync(ser, tz_hours, port)
                    last_sync = time.monotonic()

        time.sleep(1.0)


def main() -> None:
    parser = argparse.ArgumentParser(description="Sinkronisasi otomatis RTC Mochi dengan waktu global (NTP)")
    parser.add_argument("--port", default=COM_PORT, help=f"Port serial STM32 (default: {COM_PORT})")
    parser.add_argument("--tz", type=float, default=DEFAULT_TZ_HOURS, help="Offset zona waktu UTC dalam jam (default: 7 untuk WIB)")
    parser.add_argument("--no-monitor", action="store_true", help="Sinkron jam 1x lalu keluar")
    parser.add_argument("--watch", action="store_true", help="Mode siaga: otomatis sinkron setiap kali Mochi dinyalakan/dicolok USB")
    args = parser.parse_args()

    try:
        run_session(
            port=args.port,
            tz_hours=args.tz,
            monitor=not args.no_monitor,
            watch=args.watch,
        )
    except KeyboardInterrupt:
        print("\nDihentikan oleh pengguna.")


if __name__ == "__main__":
    main()

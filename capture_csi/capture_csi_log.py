#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
capture_csi_log.py - perekam data untuk espectre_zone_logger.ino

Skrip ini membaca keluaran sketch lewat kabel USB dan menyimpannya ke file CSV
yang siap dibuka di Excel atau Python (pandas / scikit-learn).

PERSIAPAN (sekali saja):
    pip install pyserial

CARA PAKAI:
    python capture_csi_log.py                 -> menampilkan daftar port
    python capture_csi_log.py COM5            -> Windows
    python capture_csi_log.py /dev/ttyACM0    -> Linux
    python capture_csi_log.py /dev/cu.usbmodem1101   -> macOS

    Tutup dulu Serial Monitor Arduino: satu port hanya bisa dipakai satu program.

SAAT BERJALAN, ketik perintah lalu tekan Enter. Perintah dikirim ke ESP32:
    t1      ajari zona 1 meter (t0 = ruangan kosong)      v   uji akurasi zona
    lwalk   beri label "walk" pada data berikutnya        f   tandai jatuh simulasi
    a       tombol batal alarm                            ?   bantuan dan status
    #teks   catatan untuk dirimu sendiri (tidak dikirim ke ESP32, disimpan di catatan.txt)
    keluar  berhenti (atau tekan Ctrl+C)

HASIL: folder rekaman_<tanggal_jam>/ berisi
    S.csv    data mentah, 4 baris per detik
    W.csv    satu baris per detik (fitur jendela 2 detik, label, tahap pipeline, zona)  <- untuk analisis
    EVT.csv  kejadian: BASELINE_TRIGGER, VERIFY_START, ALARM_START, NOTIFY, MARK_FALL, ...
    catatan.txt  catatan ketikanmu
    raw.log  semua yang keluar dari port (untuk mencari masalah)
Kolom pertama tiap CSV, host_time, adalah jam komputer saat baris diterima.
Baris W yang berlabel t_<jarak> (mis. t_1) adalah data ajar zona.
"""

import argparse
import csv
import datetime
import os
import queue
import sys
import threading
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    sys.exit("pyserial belum terpasang. Jalankan dulu:  pip install pyserial")

# Kolom setelah penanda baris (S, W, EVT). Harus sama dengan header di sketch.
COLUMNS = {
    "S": ["ms", "prob", "thr", "rssi", "motion", "ready", "label"],
    "W": ["ms", "label", "mean", "max", "sd", "frac", "rssi", "rssi_sd", "occ", "stage", "zone_m", "zone_conf"],
    "EVT": ["ms", "type", "info"],
}
# Indeks kolom (setelah penanda) yang harus berupa angka; dipakai untuk membuang baris rusak.
NUMERIC = {
    "S": [0, 1, 2, 3, 4, 5],
    "W": [0, 2, 3, 4, 5, 6, 7, 8, 10, 11],
    "EVT": [0],
}


def _is_number(text):
    try:
        float(text)
        return True
    except ValueError:
        return False


def parse_data_line(line):
    """Mengembalikan (penanda, [kolom...]) kalau baris data yang utuh, selain itu None."""
    parts = line.split(",")
    cols = COLUMNS.get(parts[0])
    if cols is None or len(parts) != len(cols) + 1:
        return None
    fields = parts[1:]
    if not fields[0].isdigit():
        return None
    for i in NUMERIC[parts[0]]:
        if not _is_number(fields[i]):
            return None
    return parts[0], fields


def host_time():
    return datetime.datetime.now().isoformat(timespec="milliseconds")


class Recorder:
    def __init__(self, folder):
        self.folder = folder
        os.makedirs(folder, exist_ok=True)
        self.files = {}
        self.writers = {}
        self.counts = {"S": 0, "W": 0, "EVT": 0}
        for tag, cols in COLUMNS.items():
            f = open(os.path.join(folder, tag + ".csv"), "w", newline="", encoding="utf-8")
            w = csv.writer(f)
            w.writerow(["host_time"] + cols)
            f.flush()
            self.files[tag] = f
            self.writers[tag] = w
        self.raw = open(os.path.join(folder, "raw.log"), "w", encoding="utf-8")
        self.notes = open(os.path.join(folder, "catatan.txt"), "w", encoding="utf-8")
        self.last_w = None

    def log_raw(self, line):
        self.raw.write("%s %s\n" % (host_time(), line))
        self.raw.flush()

    def add_note(self, text):
        self.notes.write("%s\t%s\n" % (host_time(), text))
        self.notes.flush()

    def add_data(self, tag, fields):
        self.writers[tag].writerow([host_time()] + fields)
        self.files[tag].flush()
        self.counts[tag] += 1
        if tag == "W":
            self.last_w = dict(zip(COLUMNS["W"], fields))

    def close(self):
        for f in list(self.files.values()) + [self.raw, self.notes]:
            try:
                f.close()
            except Exception:
                pass


def choose_port(arg):
    if arg:
        return arg
    ports = list(list_ports.comports())
    if not ports:
        sys.exit("Tidak ada port serial. Colokkan ESP32 dengan kabel USB yang bisa kirim data "
                 "(bukan kabel khusus pengisi daya), lalu coba lagi. "
                 "Di Windows kadang perlu driver CP210x atau CH340.")
    usb = [p for p in ports if (p.hwid or "").upper().startswith("USB")]   # ESP32 selalu lewat USB
    if len(usb) == 1:
        print("Satu perangkat USB ditemukan, dipakai: %s (%s)" % (usb[0].device, usb[0].description))
        return usb[0].device
    print("Port yang ada:")
    for p in (usb or ports):
        print("  %-14s %s" % (p.device, p.description))
    if not usb:
        print("(Tidak ada yang tampak seperti ESP32 lewat USB. Cek kabelnya: harus kabel data, bukan pengisi daya.)")
    sys.exit("Jalankan lagi dengan nama port, mis.:  python capture_csi_log.py %s" % (usb or ports)[0].device)


def open_port(name, baud, no_reset):
    ser = serial.Serial()
    ser.port = name
    ser.baudrate = baud
    ser.timeout = 0.1
    if no_reset:
        ser.dtr = False   # cegah papan restart saat port dibuka (papan dengan chip USB-serial)
        ser.rts = False
    ser.open()
    return ser


def stdin_reader(outq, stop):
    try:
        for line in sys.stdin:
            outq.put(line.rstrip("\r\n"))
            if stop.is_set():
                break
    except Exception:
        pass


def status_text(rec, started):
    secs = int(time.time() - started)
    txt = "[REKAM] %02d:%02d  S=%d W=%d EVT=%d" % (secs // 60, secs % 60, rec.counts["S"], rec.counts["W"], rec.counts["EVT"])
    w = rec.last_w
    if w:
        txt += "  | label=%s mean=%s frac=%s tahap=%s zona=%s" % (w["label"], w["mean"], w["frac"], w["stage"], w["zone_m"])
    return txt


def run(args):
    port = choose_port(args.port)
    folder = os.path.join(args.out, "rekaman_" + datetime.datetime.now().strftime("%Y%m%d_%H%M%S"))
    rec = Recorder(folder)
    print("Merekam dari %s (%d baud) ke folder: %s" % (port, args.baud, folder))
    print("Ketik perintah lalu Enter (t1, lwalk, f, a, v, ?). #teks = catatan. 'keluar' atau Ctrl+C = berhenti.")

    outq = queue.Queue()
    stop = threading.Event()
    threading.Thread(target=stdin_reader, args=(outq, stop), daemon=True).start()

    ser = None
    buf = b""
    started = time.time()
    last_status = started
    opened_at = None
    last_data = None
    warned_silent = 0.0
    send_s1_at = None

    def send(text):
        if ser is not None:
            ser.write((text + "\n").encode("utf-8"))

    try:
        while not stop.is_set():
            now = time.time()
            if args.lama and now - started >= args.lama:
                print("Waktu rekam %d detik habis." % args.lama)
                break

            if ser is None:
                try:
                    ser = open_port(port, args.baud, args.tanpa_reset)
                except (serial.SerialException, OSError) as e:
                    print("Port %s belum bisa dibuka (%s). Mencoba lagi..." % (port, e))
                    time.sleep(2)
                    continue
                buf = b""
                opened_at = time.time()
                send_s1_at = opened_at + 1.5          # beri waktu kalau papan restart saat port dibuka
                print("Terhubung ke %s." % port)

            try:
                chunk = ser.read(max(1, ser.in_waiting))
                if chunk:
                    buf += chunk
                    if len(buf) > 8192 and b"\n" not in buf:
                        buf = b""                      # sampah tanpa baris baru
                while b"\n" in buf:
                    raw, buf = buf.split(b"\n", 1)
                    line = raw.decode("utf-8", errors="replace").strip()
                    if not line:
                        continue
                    rec.log_raw(line)
                    data = parse_data_line(line)
                    if data is not None:
                        tag, fields = data
                        rec.add_data(tag, fields)
                        last_data = time.time()
                        if tag == "EVT":
                            print(">>> " + line)
                    elif line.startswith("[") or line.startswith("#"):
                        print(line)
                        if line.startswith("# ==="):   # papan baru saja restart: baris S perlu dihidupkan lagi
                            send_s1_at = time.time() + 0.5

                if send_s1_at is not None and time.time() >= send_s1_at:
                    send_s1_at = None
                    send("s1")

                while True:
                    try:
                        cmd = outq.get_nowait()
                    except queue.Empty:
                        break
                    cmd = cmd.strip()
                    if not cmd:
                        continue
                    if cmd.lower() in ("keluar", "exit", "quit"):
                        stop.set()
                        break
                    if cmd.startswith("#"):
                        rec.add_note(cmd[1:].strip())
                        print("(catatan disimpan)")
                        continue
                    send(cmd)
            except (serial.SerialException, OSError) as e:
                print("Koneksi putus (%s). Mencoba menyambung lagi..." % e)
                try:
                    ser.close()
                except Exception:
                    pass
                ser = None
                time.sleep(1)
                continue

            now = time.time()
            if now - last_status >= 5.0:
                last_status = now
                print(status_text(rec, started))
            if ser is not None and last_data is None and opened_at is not None \
                    and now - opened_at > 12 and now - warned_silent > 30:
                warned_silent = now
                print("Belum ada baris data dari ESP32. Cek: sketch yang benar sudah di-upload? "
                      "Serial Monitor Arduino sudah ditutup? Baud 115200?")
    except KeyboardInterrupt:
        print()
    finally:
        stop.set()
        if ser is not None:
            try:
                ser.close()
            except Exception:
                pass
        rec.close()
        print("Selesai. Folder: %s" % os.path.abspath(folder))
        print("  S.csv   : %d baris (data mentah, 4 per detik)" % rec.counts["S"])
        print("  W.csv   : %d baris (satu per detik, untuk analisis)" % rec.counts["W"])
        print("  EVT.csv : %d baris (kejadian)" % rec.counts["EVT"])
    return 0


def main():
    ap = argparse.ArgumentParser(description="Perekam data untuk espectre_zone_logger.ino")
    ap.add_argument("port", nargs="?", help="nama port, mis. COM5 atau /dev/ttyACM0 (kosong = tampilkan daftar)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--out", default=".", help="folder tempat folder rekaman dibuat (bawaan: folder ini)")
    ap.add_argument("--lama", type=int, default=0, help="berhenti otomatis setelah sekian detik (bawaan: sampai Ctrl+C)")
    ap.add_argument("--tanpa-reset", action="store_true",
                    help="jangan tarik sinyal DTR/RTS saat membuka port (mencegah papan restart; "
                         "kalau tidak ada keluaran sama sekali, jalankan tanpa opsi ini)")
    return run(ap.parse_args())


if __name__ == "__main__":
    sys.exit(main())

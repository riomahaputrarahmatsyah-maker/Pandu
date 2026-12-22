#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
latih_jatuh.py - melatih dan menguji deteksi jatuh dari rekaman capture_csi_log.py

Satu perintah, semua angka untuk Bab 3 keluar sekaligus.

PERSIAPAN (sekali saja):
    pip install pandas numpy scikit-learn

SIAPKAN DATA - satu folder per relawan, rekam langsung ke foldernya:
    python capture_csi_log.py COM6 --out data/bintang
    python capture_csi_log.py COM6 --out data/rio
    python capture_csi_log.py COM6 --out data/lintang
  Hasil: data/<nama>/rekaman_<tanggal_jam>/W.csv  (dan EVT.csv)

LABEL SAAT MEREKAM (ketik di jendela capture_csi_log.py, lalu Enter):
    lempty1  lstand1  lwalk1  lsquat1  lfall1
            angka = nomor uji. Naikkan tiap uji baru (lwalk1, lwalk2, ...).
            Satu uji = satu aktivitas, lalu ketik  l  dan diam sampai uji berikutnya.
    f       satu huruf, tepat saat relawan jatuh. Dicatat sebagai MARK_FALL dan memberi label
            'fall' selama 5 detik. Jendela di 5 detik inilah yang diajarkan sebagai "jatuh".
    l       hapus label. Ketik setelah relawan berbaring ~20 detik, SEBELUM bangun
    a       batalkan alarm. Tekan HANYA setelah baris ALARM_START muncul
  Mulailah merekam dengan ruangan kosong dan diam: itu sekaligus kalibrasi dan uji 'empty'.

JALANKAN:
    python latih_jatuh.py
    python latih_jatuh.py --data folder_lain --k 2

HASIL (di folder --keluar, bawaan folder ini):
    hasil_evaluasi.txt   semua angka dan matriks konfusi, tinggal disalin ke Bab 3
    model_jatuh.h        pohon keputusan untuk ESP32-S3. Di sketch:
                             #include "model_jatuh.h"
                             if (prediksiAktivitas(f) == KELAS_FALL) { ...jadikan pemicu... }
                         f[] = fitur satu jendela dari computeFeatures() di sketch.

CARA MENGUJI (kenapa angkanya jujur):
  - Model dilatih dari dua relawan dan diuji pada relawan ketiga, diulang untuk tiap relawan.
    Jendela bertetangga saling mirip, jadi menguji pada orang yang sama membuat hasil
    tampak lebih bagus daripada kenyataannya.
  - Hitungan utama per UJI, bukan per jendela: satu uji jatuh "terdeteksi" bila model
    memprediksi jatuh pada >= k jendela berturut-turut (bawaan k = 2). Satu uji bukan-jatuh
    yang memenuhi syarat yang sama dihitung alarm palsu.
  - Kelas "jatuh" untuk pelatihan = jendela yang bergerak di dalam 5 detik tanda f. Jendela
    berbaring diam sesudahnya tidak diajarkan sebagai jatuh: fase itu ditangani tahap verifikasi
    diam di sketch, bukan oleh model.
"""

import argparse
import datetime
import glob
import os
import re
import sys

try:
    import numpy as np
    import pandas as pd
    from sklearn.ensemble import RandomForestClassifier
    from sklearn.metrics import confusion_matrix, f1_score, precision_score, recall_score
    from sklearn.neighbors import KNeighborsClassifier
    from sklearn.pipeline import make_pipeline
    from sklearn.preprocessing import StandardScaler
    from sklearn.tree import DecisionTreeClassifier, _tree
except ImportError:
    sys.exit("Pustaka belum terpasang. Jalankan dulu:  pip install pandas numpy scikit-learn")

# Urutan fitur SAMA dengan f[0..5] pada computeFeatures() di sketch.
FITUR = ["mean", "max", "sd", "frac", "rssi", "rssi_sd"]
KELAS = ["empty", "stand", "walk", "squat", "fall"]
ALIAS = {"kosong": "empty", "berdiri": "stand", "jalan": "walk", "berjalan": "walk",
         "jongkok": "squat", "jatuh": "fall"}
MOVE_FRAC = 0.25    # sama dengan MOVE_FRAC di sketch: di bawah ini jendela dianggap diam
TRIG_FRAC = 0.50    # sama dengan TRIG_FRAC di sketch: pemicu "satu ambang"
TOL_ALARM_S = 30    # ALARM_START paling lama 30 detik setelah tanda jatuh = alarm yang benar

# (nama tampil, jenis model, kolom fitur yang dipakai)
MODEL = [
    ("kNN (k=5)", "kNN", FITUR),
    ("Pohon keputusan", "Pohon", FITUR),
    ("Pohon tanpa RSSI", "Pohon", FITUR[:4]),
    ("Random forest", "RandomForest", FITUR),
]

LAPORAN = []


def cetak(teks=""):
    print(teks)
    LAPORAN.append(teks)


def pct(x):
    return "-" if x != x else "%.0f%%" % (100.0 * x)    # x != x berarti NaN


def f1d(x):
    return "-" if x != x else "%.1f" % x


def pecah_label(label):
    """'squat3' -> ('squat', 'squat3'); 'fall_2' -> ('fall', 'fall2'). Selain kelas dikenal -> (None, None)."""
    s = str(label).strip().lower()
    m = re.match(r"^(.*?)[_.\-]?(\d*)$", s)
    dasar, angka = m.group(1), m.group(2)
    dasar = ALIAS.get(dasar, dasar)
    if dasar in KELAS:
        return dasar, dasar + angka
    return None, None


def waktu_detik(seri):
    return (pd.to_datetime(seri) - pd.Timestamp("1970-01-01")).dt.total_seconds()


def baca_semua(root):
    jalur = sorted(glob.glob(os.path.join(root, "*", "*", "W.csv")))
    if not jalur:
        sys.exit("Tidak ada data di '%s'. Susun foldernya begini:\n"
                 "  %s/<nama_relawan>/rekaman_<tanggal_jam>/W.csv" % (root, root))
    w_list, e_list = [], []
    for p in jalur:
        folder = os.path.dirname(p)
        orang = os.path.basename(os.path.dirname(folder))
        sesi = orang + "/" + os.path.basename(folder)
        w = pd.read_csv(p, dtype={"label": str})
        hilang = [c for c in ["host_time", "label"] + FITUR if c not in w.columns]
        if hilang:
            sys.exit("%s: kolom %s tidak ada. Pakai W.csv dari capture_csi_log.py." % (p, ", ".join(hilang)))
        if len(w) == 0:
            continue
        w["t"] = waktu_detik(w["host_time"])
        w["relawan"] = orang
        w["sesi"] = sesi
        w_list.append(w)
        pe = os.path.join(folder, "EVT.csv")
        if os.path.exists(pe):
            ev = pd.read_csv(pe, dtype={"type": str})
            if len(ev) and "host_time" in ev.columns and "type" in ev.columns:
                ev["t"] = waktu_detik(ev["host_time"])
                ev["relawan"] = orang
                ev["sesi"] = sesi
                e_list.append(ev)
    if not w_list:
        sys.exit("Semua W.csv kosong. Rekam dulu dengan capture_csi_log.py.")
    w = pd.concat(w_list, ignore_index=True)
    if e_list:
        e = pd.concat(e_list, ignore_index=True)
    else:
        e = pd.DataFrame(columns=["t", "type", "sesi", "relawan"])
    return w, e


def beri_uji(w):
    """Memberi kolom: kelas, uji (nomor uji, -1 = tidak dipakai), buang (jendela yang tidak diajarkan)."""
    w = w.sort_values(["sesi", "t"]).reset_index(drop=True)
    kelas, kunci = [], []
    sebelum, sesi_lalu = None, None
    for s, lab in zip(w["sesi"], w["label"]):
        k, nama = pecah_label(lab)
        if s != sesi_lalu:
            sebelum = None
        sesi_lalu = s
        if k is None:
            key = None
        elif str(lab).strip().lower() == "fall" and sebelum is not None and sebelum.startswith("fall"):
            key = sebelum          # denyut 'f' di tengah uji jatuh = masih uji yang sama
        else:
            key = nama
        kelas.append(k)
        kunci.append(key)
        sebelum = key
    w["kelas"] = kelas
    ids, n = [], 0
    prev, prev_s = None, None
    for s, key in zip(w["sesi"], kunci):
        if key is None:
            ids.append(-1)
        else:
            if key != prev or s != prev_s:
                n += 1
            ids.append(n)
        prev, prev_s = key, s
    w["uji"] = ids

    jatuh = (w["kelas"] == "fall") & (w["uji"] >= 0)
    w["pulsa"] = w["label"].astype(str).str.strip().str.lower().eq("fall")      # 5 detik dari perintah f
    w["ada_tanda"] = jatuh & w.groupby("uji")["pulsa"].transform("any")        # uji jatuh ini punya tanda f
    w["diam_jatuh"] = jatuh & (w["frac"] < MOVE_FRAC - 0.01)                    # berbaring diam
    w["konteks_jatuh"] = jatuh & w["ada_tanda"] & ~w["pulsa"]                   # sebelum f / sesudah 5 detik
    w["buang"] = w["diam_jatuh"] | w["konteks_jatuh"]
    return w


def periksa_uji(w):
    pesan = []
    sub = w[w["uji"] >= 0]
    for uji, g in sub.groupby("uji"):
        if g["kelas"].iloc[0] != "fall" and len(g) > 90:
            pesan.append("uji berlabel '%s' (%s) berisi %d jendela; mungkin beberapa uji tergabung. "
                         "Beri nomor tiap uji (lwalk1, lwalk2, ...)." % (g["label"].iloc[0], g["sesi"].iloc[0], len(g)))
    return pesan[:5]


def buat_model(jenis, kedalaman, seed=0):
    if jenis == "kNN":
        return make_pipeline(StandardScaler(), KNeighborsClassifier(n_neighbors=5, weights="distance"))
    if jenis == "Pohon":
        return DecisionTreeClassifier(max_depth=kedalaman, min_samples_leaf=5,
                                      class_weight="balanced", random_state=seed)
    if jenis == "RandomForest":
        return RandomForestClassifier(n_estimators=100, max_depth=6, min_samples_leaf=3,
                                      class_weight="balanced", random_state=seed, n_jobs=1)
    raise ValueError(jenis)


def prediksi_silang(w, grup, jenis, kolom, kedalaman):
    """Tebakan tiap jendela dari model yang TIDAK pernah melihat relawan (atau sesi) itu."""
    pred = pd.Series(np.nan, index=w.index, dtype=object)
    dipakai = w["kelas"].notna()
    latih_ok = dipakai & ~w["buang"]
    for g in sorted(w.loc[dipakai, grup].unique()):
        te = dipakai & (w[grup] == g)
        tr = latih_ok & (w[grup] != g)
        if tr.sum() < 10 or w.loc[tr, "kelas"].nunique() < 2:
            continue
        m = buat_model(jenis, kedalaman)
        m.fit(w.loc[tr, kolom].to_numpy(), w.loc[tr, "kelas"].to_numpy())
        pred.loc[te] = m.predict(w.loc[te, kolom].to_numpy())
    return pred


def uji_terpicu(w, trig, k):
    """Satu baris per uji. terpicu = ada >= k jendela berturut-turut yang memicu."""
    hasil = []
    sub = w[w["uji"] >= 0]
    for uji, g in sub.groupby("uji", sort=False):
        t = trig.loc[g.index].to_numpy(dtype=bool)
        run, kena = 0, False
        for v in t:
            run = run + 1 if v else 0
            if run >= k:
                kena = True
                break
        hasil.append((uji, g["kelas"].iloc[0], g["relawan"].iloc[0], kena))
    return pd.DataFrame(hasil, columns=["uji", "kelas", "relawan", "terpicu"])


def ringkas(tbl):
    j = tbl[tbl["kelas"] == "fall"]
    lain = tbl[tbl["kelas"] != "fall"]
    tp, fp = int(j["terpicu"].sum()), int(lain["terpicu"].sum())
    nj, nl = len(j), len(lain)
    nan = float("nan")
    return {
        "nj": nj, "tp": tp, "nl": nl, "fp": fp,
        "recall": tp / float(nj) if nj else nan,
        "fa10": 10.0 * fp / nl if nl else nan,
        "akurasi": (tp + nl - fp) / float(nj + nl) if (nj + nl) else nan,
    }


def baris_hasil(nama, r):
    return "   %-30s %-18s %-14s %-9s %s" % (
        nama,
        "%d/%d (%s)" % (r["tp"], r["nj"], pct(r["recall"])),
        "%d/%d" % (r["fp"], r["nl"]),
        f1d(r["fa10"]),
        pct(r["akurasi"]))


def rincian_alarm_palsu(tbl):
    out = []
    for c in KELAS:
        if c == "fall":
            continue
        s = tbl[tbl["kelas"] == c]
        if len(s):
            out.append("%s %d/%d" % (c, int(s["terpicu"].sum()), len(s)))
    return ", ".join(out)


def metrik_jendela(w, pred):
    m = w["kelas"].notna() & ~w["buang"] & pred.notna()
    if int(m.sum()) == 0:
        return None
    y, p = w.loc[m, "kelas"].to_numpy(), pred.loc[m].to_numpy()
    ada_y = [c for c in KELAS if c in set(y)]
    semua = [c for c in KELAS if c in set(y) | set(p)]
    yb, pb = (y == "fall"), (p == "fall")
    return {
        "n": len(y),
        "acc": float(np.mean(y == p)),
        "f1": float(f1_score(y, p, labels=ada_y, average="macro", zero_division=0)),
        "rec": float(recall_score(yb, pb, zero_division=0)),
        "pre": float(precision_score(yb, pb, zero_division=0)),
        "kelas": semua,
        "cm": confusion_matrix(y, p, labels=semua),
    }


def hasil_pipeline(e):
    """Hitungan dari EVT.csv: apa yang benar-benar dilakukan pipeline di ESP32."""
    if e.empty or "type" not in e.columns:
        return None
    marks = alarms = pemicu = tp = fa = 0
    for sesi, g in e.groupby("sesi"):
        m = g.loc[g["type"] == "MARK_FALL", "t"].to_numpy()
        a = g.loc[g["type"] == "ALARM_START", "t"].to_numpy()
        pemicu += int((g["type"] == "BASELINE_TRIGGER").sum())
        marks += len(m)
        alarms += len(a)
        for x in m:
            if np.any((a - x >= -5) & (a - x <= TOL_ALARM_S)):
                tp += 1
        for y in a:
            if not np.any((y - m >= -5) & (y - m <= TOL_ALARM_S)):
                fa += 1
    return {"marks": marks, "tp": tp, "fa": fa, "alarms": alarms, "pemicu": pemicu}


# ---------------------------------------------------------------------------
# Pohon keputusan -> teks dan kode C
# ---------------------------------------------------------------------------
def _kelas_tunggal(t, node):
    """Indeks kelas bila SEMUA daun di bawah node memberi jawaban sama (cabangnya tak berguna), selain itu None."""
    if t.feature[node] == _tree.TREE_UNDEFINED:
        return int(np.argmax(t.value[node][0]))
    a = _kelas_tunggal(t, t.children_left[node])
    b = _kelas_tunggal(t, t.children_right[node])
    return a if (a is not None and a == b) else None


def _lit(x):
    """Angka float C yang sah: 3 -> 3.0f, 0.6 -> 0.600000024f."""
    s = "%.9g" % x
    if not any(ch in s for ch in ".eEn"):
        s += ".0"
    return s + "f"


def susun_pohon(clf, kolom):
    """-> (baris teks untuk laporan, baris kode C). Cabang yang jawabannya sama dilipat."""
    t = clf.tree_
    kelas = [str(c) for c in clf.classes_]
    idx_asli = [FITUR.index(c) for c in kolom]
    teks, kode, jumlah_if = [], [], [0]

    def rec(node, d):
        pad = "  " * d
        s = _kelas_tunggal(t, node)
        if s is not None:
            teks.append("%s|--- kelas: %s" % ("|   " * (d - 1), kelas[s]))
            kode.append("%sreturn %d;  // %s" % (pad, s, kelas[s]))
            return
        fi = idx_asli[int(t.feature[node])]
        thr = float(t.threshold[node])
        jumlah_if[0] += 1
        teks.append("%s|--- %s <= %.4g" % ("|   " * (d - 1), FITUR[fi], thr))
        kode.append("%sif (f[%d] <= %s) {  // %s" % (pad, fi, _lit(thr), FITUR[fi]))
        rec(t.children_left[node], d + 1)
        teks.append("%s|--- %s >  %.4g" % ("|   " * (d - 1), FITUR[fi], thr))
        kode.append("%s} else {" % pad)
        rec(t.children_right[node], d + 1)
        kode.append("%s}" % pad)

    rec(0, 1)
    return teks, kode, jumlah_if[0]


def tulis_header(clf, kolom, path, asal):
    teks, kode, _ = susun_pohon(clf, kolom)
    kelas = [str(c) for c in clf.classes_]
    enum = ", ".join("KELAS_%s = %d" % (c.upper(), i) for i, c in enumerate(kelas))
    isi = [
        "// model_jatuh.h - dibuat otomatis oleh latih_jatuh.py. Jangan diedit tangan.",
        "// %s" % asal,
        "// f[] = fitur satu jendela, urutan SAMA dengan computeFeatures() di sketch:",
        "//   f[0]=mean  f[1]=max  f[2]=sd  f[3]=frac  f[4]=rssi  f[5]=rssi_sd",
        "// Pemakaian:  #include \"model_jatuh.h\"",
        "//             if (prediksiAktivitas(f) == KELAS_FALL) { /* jadikan pemicu */ }",
        "#pragma once",
        "enum KelasAktivitas { %s };" % enum,
        "static inline int prediksiAktivitas(const float *f) {",
    ] + kode + ["}", ""]
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("\n".join(isi))


def simpan_laporan(keluar):
    jalur = os.path.join(keluar, "hasil_evaluasi.txt")
    with open(jalur, "w", encoding="utf-8") as fh:
        fh.write("\n".join(LAPORAN) + "\n")
    print("\nLaporan disimpan: %s" % os.path.abspath(jalur))


def main():
    ap = argparse.ArgumentParser(description="Melatih dan menguji deteksi jatuh dari rekaman capture_csi_log.py")
    ap.add_argument("--data", default="data", help="folder data: data/<relawan>/rekaman_*/W.csv (bawaan: data)")
    ap.add_argument("--k", type=int, default=2,
                    help="jumlah jendela berturut-turut yang harus memicu agar satu uji terdeteksi (bawaan: 2)")
    ap.add_argument("--kedalaman", type=int, default=4, help="kedalaman maksimum pohon keputusan (bawaan: 4)")
    ap.add_argument("--tanpa-rssi", action="store_true",
                    help="paksa ekspor pohon yang hanya memakai 4 fitur gerak. Bawaan: dipilih otomatis yang lebih baik")
    ap.add_argument("--keluar", default=".", help="folder untuk hasil_evaluasi.txt dan model_jatuh.h (bawaan: folder ini)")
    args = ap.parse_args()
    if args.k < 1:
        sys.exit("--k minimal 1")
    os.makedirs(args.keluar, exist_ok=True)

    w, e = baca_semua(args.data)
    w = beri_uji(w)
    dipakai = w["kelas"].notna()
    relawan = sorted(w["relawan"].unique())

    cetak("=" * 72)
    cetak("DETEKSI JATUH - LAPORAN EVALUASI")
    cetak("data: %s" % os.path.abspath(args.data))
    cetak("relawan: %s | k = %d jendela berturut-turut" % (", ".join(relawan), args.k))
    cetak("=" * 72)

    cetak("")
    cetak("1. DATA")
    cetak("   %-8s %5s %9s" % ("kelas", "uji", "jendela"))
    peringatan = []
    for c in KELAS:
        m = w["kelas"] == c
        n_uji = int(w.loc[m, "uji"].nunique())
        n_win = int((m & ~w["buang"]).sum())
        cetak("   %-8s %5d %9d" % (c, n_uji, n_win))
        if n_uji == 0:
            peringatan.append("kelas '%s' belum ada rekamannya" % c)
        elif n_uji < 10:
            peringatan.append("kelas '%s' baru %d uji (rencana: minimal 10 per relawan)" % (c, n_uji))
    cetak("   uji per relawan:")
    for p in relawan:
        sub = w[(w["relawan"] == p) & dipakai]
        cetak("     %-10s %s" % (p, "  ".join("%s %d" % (c, sub.loc[sub["kelas"] == c, "uji"].nunique()) for c in KELAS)))
    n_diam = int(w["diam_jatuh"].sum())
    n_kon = int((w["konteks_jatuh"] & ~w["diam_jatuh"]).sum())
    if n_diam or n_kon:
        cetak("   Jendela uji jatuh yang tidak diajarkan sebagai 'jatuh': %d diam (berbaring), %d di luar 5 detik tanda f." % (n_diam, n_kon))
    tanpa = int(w.loc[(w["kelas"] == "fall") & (w["uji"] >= 0) & ~w["ada_tanda"], "uji"].nunique())
    if tanpa:
        peringatan.append("%d uji jatuh tanpa tanda f. Jendela yang bergerak di uji itu dipakai seluruhnya sebagai 'jatuh'; "
                          "hasilnya lebih kasar. Tekan f saat relawan jatuh." % tanpa)
    lab = w["label"].astype(str).str.strip()
    asing = lab[w["kelas"].isna() & (lab.str.lower() != "none")].value_counts()
    if len(asing):
        peringatan.append("label tidak dikenal, diabaikan: " + ", ".join("%s (%d)" % (k_, v_) for k_, v_ in asing.head(6).items())
                          + ". Salah ketik? Yang dikenal: empty, stand, walk, squat, fall + nomor uji.")
    peringatan += periksa_uji(w)
    for p in peringatan:
        cetak("   PERINGATAN: " + p)

    n_jatuh = int(w.loc[w["kelas"] == "fall", "uji"].nunique())
    n_lain = int(w.loc[dipakai & (w["kelas"] != "fall"), "uji"].nunique())
    if n_jatuh == 0 or n_lain == 0:
        cetak("")
        cetak("Belum bisa dievaluasi. Perlu rekaman jatuh (lfall1 + f) DAN rekaman aktivitas lain (lwalk1, lsquat1, ...).")
        simpan_laporan(args.keluar)
        return 1

    if len(relawan) >= 2:
        grup, cara = "relawan", "tinggalkan-satu-relawan"
    elif w.loc[dipakai, "sesi"].nunique() >= 2:
        grup, cara = "sesi", "tinggalkan-satu-sesi"
        cetak("   PERINGATAN: hanya 1 relawan, jadi diuji per sesi rekaman. Hasilnya lebih optimistis daripada antar-orang.")
    else:
        cetak("")
        cetak("Data terlalu sedikit untuk validasi: rekam minimal 2 relawan atau 2 sesi.")
        simpan_laporan(args.keluar)
        return 1

    # ---- 2. hasil tingkat uji ----
    hasil = []        # (nama, ringkasan, tabel uji)
    t0 = uji_terpicu(w, w["frac"] >= TRIG_FRAC, 1)
    hasil.append(("Ambang tunggal (sketch awal)", ringkas(t0), t0))
    preds = {}
    for nama, jenis, kolom in MODEL:
        pred = prediksi_silang(w, grup, jenis, kolom, args.kedalaman)
        preds[nama] = pred
        tbl = uji_terpicu(w, pred == "fall", args.k)
        hasil.append((nama, ringkas(tbl), tbl))
    ringkasan = dict((n, r) for n, r, t in hasil)
    tabel = dict((n, t) for n, r, t in hasil)

    cetak("")
    cetak("2. HASIL PER UJI  (validasi %s; angka ini yang dibandingkan dengan target Bab 1.3)" % cara)
    cetak("   %-30s %-18s %-14s %-9s %s" % ("model", "jatuh terdeteksi", "alarm palsu", "per 10 uji", "akurasi uji"))
    for nama, r, tbl in hasil:
        cetak(baris_hasil(nama, r))
    cetak("   Alarm palsu = uji bukan-jatuh yang ikut terpicu. Akurasi uji = (jatuh terdeteksi + bukan-jatuh tidak terpicu) / semua uji.")
    cetak("   Ambang tunggal = aturan 'porsi gerak >= %.2f pada 1 jendela' (tanpa verifikasi diam)." % TRIG_FRAC)
    cetak("   Pengaruh k pada Pohon keputusan (makin besar k, makin sedikit alarm palsu tetapi makin banyak jatuh terlewat):")
    for kk in (1, 2, 3):
        rk = ringkas(uji_terpicu(w, preds["Pohon keputusan"] == "fall", kk))
        cetak("     k=%d  jatuh terdeteksi %d/%d (%s), alarm palsu %s per 10 uji, akurasi uji %s%s" %
              (kk, rk["tp"], rk["nj"], pct(rk["recall"]), f1d(rk["fa10"]), pct(rk["akurasi"]),
               "   <- dipakai di atas" if kk == args.k else ""))

    # ---- 3. hasil per jendela ----
    cetak("")
    cetak("3. HASIL PER JENDELA  (semua jendela berlabel, sama-sama tinggalkan-satu-%s)" % grup)
    cetak("   %-20s %8s %9s %12s %13s" % ("model", "jendela", "akurasi", "F1 (macro)", "jatuh: recall/presisi"))
    for nama, jenis, kolom in MODEL:
        mj = metrik_jendela(w, preds[nama])
        if mj is None:
            continue
        cetak("   %-20s %8d %9s %12.2f %13s" % (nama, mj["n"], pct(mj["acc"]), mj["f1"],
                                                  "%s / %s" % (pct(mj["rec"]), pct(mj["pre"]))))

    # ---- model yang dipasang: yang mana ----
    if args.tanpa_rssi:
        nama_pohon, alasan = "Pohon tanpa RSSI", "dipaksa lewat --tanpa-rssi"
    else:
        a, b = ringkasan["Pohon keputusan"], ringkasan["Pohon tanpa RSSI"]
        ka = (round(a["akurasi"], 4), -a["fa10"])
        kb = (round(b["akurasi"], 4), -b["fa10"])
        if ka > kb:
            nama_pohon, alasan = "Pohon keputusan", "akurasi uji lebih tinggi daripada tanpa RSSI"
        elif kb > ka:
            nama_pohon, alasan = "Pohon tanpa RSSI", "akurasi uji lebih tinggi daripada dengan RSSI"
        else:
            nama_pohon, alasan = "Pohon tanpa RSSI", "hasilnya sama dengan yang memakai RSSI, dan RSSI mudah berubah antar ruangan"
    kolom_ekspor = FITUR[:4] if nama_pohon == "Pohon tanpa RSSI" else FITUR
    mj = metrik_jendela(w, preds[nama_pohon])
    tbl_pohon = tabel[nama_pohon]
    r_pohon = ringkasan[nama_pohon]

    # ---- 4. rincian model yang dipasang ----
    cetak("")
    cetak("4. RINCIAN '%s' (model yang diekspor ke ESP32; dipilih karena %s)" % (nama_pohon, alasan))
    if mj is not None:
        cetak("   Matriks konfusi per jendela (baris = sebenarnya, kolom = tebakan):")
        kl = mj["kelas"]
        cetak("   %-8s" % "" + "".join("%8s" % c for c in kl) + "   benar")
        for i, c in enumerate(kl):
            tot = int(mj["cm"][i].sum())
            if tot == 0:
                continue
            cetak("   %-8s" % c + "".join("%8d" % v for v in mj["cm"][i]) +
                  "   %s" % pct(mj["cm"][i][i] / float(tot)))
    cetak("   Uji bukan-jatuh yang ikut terpicu, per kelas: %s" % rincian_alarm_palsu(tbl_pohon))
    cetak("   Untuk pembanding, ambang tunggal:             %s" % rincian_alarm_palsu(t0))
    if len(relawan) >= 2:
        cetak("   Per relawan yang diuji (model tidak pernah melihat datanya):")
        for p in relawan:
            rp = ringkas(tbl_pohon[tbl_pohon["relawan"] == p])
            cetak("     %-10s jatuh %d/%d, alarm palsu %d/%d (%s per 10 uji)" %
                  (p, rp["tp"], rp["nj"], rp["fp"], rp["nl"], f1d(rp["fa10"])))

    # ---- 5. pipeline di ESP32 ----
    cetak("")
    cetak("5. PIPELINE DI ESP32 (apa adanya, dari EVT.csv; model belum terlibat)")
    pp = hasil_pipeline(e)
    if pp is None or pp["marks"] == 0:
        cetak("   Tidak ada tanda jatuh (MARK_FALL) di EVT.csv. Pastikan menekan f saat relawan jatuh dan merekam lewat capture_csi_log.py.")
    else:
        nl = r_pohon["nl"]
        cetak("   tanda jatuh (f)                      : %d" % pp["marks"])
        cetak("   alarm muncul <= %d detik setelahnya  : %d (%s)" % (TOL_ALARM_S, pp["tp"], pct(pp["tp"] / float(pp["marks"]))))
        fa10 = 10.0 * pp["fa"] / nl if nl else float("nan")
        cetak("   alarm palsu (tanpa tanda jatuh)      : %d  -> %s per 10 uji bukan-jatuh" % (pp["fa"], f1d(fa10)))
        cetak("   pemicu ambang tunggal (BASELINE)     : %d" % pp["pemicu"])
        cetak("   lolos verifikasi diam (ALARM_START)  : %d" % pp["alarms"])

    # ---- 6. latih akhir dan ekspor ----
    cetak("")
    cetak("6. MODEL AKHIR (dilatih dari semua relawan, kedalaman maksimum %d)" % args.kedalaman)
    siap = dipakai & ~w["buang"]
    cetak("   Jendela latih: " + ", ".join("%s %d" % (c, int((siap & (w["kelas"] == c)).sum())) for c in KELAS))
    clf = buat_model("Pohon", args.kedalaman).fit(w.loc[siap, kolom_ekspor].to_numpy(), w.loc[siap, "kelas"].to_numpy())
    teks, _, n_if = susun_pohon(clf, kolom_ekspor)
    for b in teks:
        cetak("   " + b)
    if "fall" in list(clf.classes_):
        jalur_h = os.path.join(args.keluar, "model_jatuh.h")
        asal = "dilatih %s dari %d jendela, relawan: %s, fitur: %s" % (
            datetime.date.today().isoformat(), int(siap.sum()), ", ".join(relawan), ", ".join(kolom_ekspor))
        tulis_header(clf, kolom_ekspor, jalur_h, asal)
        cetak("   Tersimpan: %s (%d percabangan)" % (os.path.abspath(jalur_h), n_if))
    else:
        cetak("   Kelas 'fall' tidak ada di data latih, model tidak diekspor.")

    # ---- 7. target ----
    cetak("")
    cetak("7. TARGET BAB 1.3 (tujuan 3), memakai '%s'" % nama_pohon)
    ok_ak = r_pohon["akurasi"] >= 0.90
    ok_fa = r_pohon["fa10"] <= 3.0
    cetak("   Akurasi uji >= 90%%            : %s  -> %s" % (pct(r_pohon["akurasi"]), "tercapai" if ok_ak else "belum tercapai"))
    cetak("   Alarm palsu <= 3 per 10 uji   : %s  -> %s" % (f1d(r_pohon["fa10"]), "tercapai" if ok_fa else "belum tercapai"))
    cetak("   Waktu pemrosesan < 300 ms     : ukur di ESP32-S3, bukan di laptop. Bungkus satu panggilan model dengan micros():")
    cetak("       uint32_t t0 = micros();  int k = prediksiAktivitas(f);  uint32_t dt = micros() - t0;")
    cetak("     Cetak dt untuk 100 jendela, lalu laporkan rerata dan maksimumnya.")
    ambang = ringkasan["Ambang tunggal (sketch awal)"]
    if r_pohon["fa10"] >= ambang["fa10"]:
        cetak("   Catatan: model tidak mengurangi alarm palsu dibanding ambang tunggal. Laporkan apa adanya;")
        cetak("   pemicu pada integrasi boleh tetap ambang tunggal.")
    elif r_pohon["recall"] < ambang["recall"] - 0.10:
        cetak("   Catatan: model mengurangi alarm palsu tetapi melewatkan %d dari %d jatuh (ambang tunggal: %d). Coba --k 1 dan lihat harganya."
              % (r_pohon["nj"] - r_pohon["tp"], r_pohon["nj"], ambang["nj"] - ambang["tp"]))
    cetak("   Catatan: kalau akurasi di bawah 90%, itu hasil yang sah. Laporkan dan bahas penyebabnya di Bab 3.3.")

    simpan_laporan(args.keluar)
    return 0


if __name__ == "__main__":
    sys.exit(main())

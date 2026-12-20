"""Standalone GUI & CLI installer for NBT-DriveStats (BMW NBT ID4).

Usage:
    python nbt_drivestats_installer.py                           # GUI window
    python nbt_drivestats_installer.py --cli install --host 192.168.16.100
    python nbt_drivestats_installer.py --cli uninstall --host 192.168.16.100
    python nbt_drivestats_installer.py --cli probe --host 192.168.16.100
"""
import argparse
import getpass
import json
import pathlib
import sys
import threading
import tkinter as tk
from tkinter import ttk, scrolledtext
import paramiko


def payload_root():
    if getattr(sys, "frozen", False) and hasattr(sys, "_MEIPASS"):
        return pathlib.Path(sys._MEIPASS) / "payload"
    return pathlib.Path(__file__).resolve().parent / "payload"


def connect_ssh(host, port, user, password):
    c = paramiko.SSHClient()
    c.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    c.connect(host, port=port, username=user, password=password,
              look_for_keys=False, allow_agent=False, timeout=10)
    return c


def run_ssh(c, cmd, timeout=20):
    _, o, e = c.exec_command(cmd, timeout=timeout)
    return o.read().decode("utf-8", errors="replace"), e.read().decode("utf-8", errors="replace")


def upload_bytes(c, data, remote_path, mode):
    cmd = f"rm -f {remote_path} && cat > {remote_path} && chmod {mode} {remote_path}"
    i, o, e = c.exec_command(cmd, timeout=30)
    i.write(data)
    i.channel.shutdown_write()
    o.read()
    err = e.read().decode("utf-8", errors="replace").strip()
    if err:
        raise RuntimeError(f"Upload {remote_path}: {err}")


def do_install(host, port, user, password, log=print):
    pdir = payload_root()
    manifest = json.loads((pdir / "manifest.json").read_text(encoding="utf-8"))
    rt_dir = manifest["rt_dir"]
    plugin_dir = manifest["plugin_dir"]

    log(f"Connecting to {user}@{host}:{port}...")
    c = connect_ssh(host, port, user, password)
    try:
        cur, _ = run_ssh(c, f"cat {rt_dir}/slot 2>/dev/null")
        cur = cur.strip()
        target_slot = "b" if cur == "a" else "a"
        slot_path = f"{rt_dir}/slot-{target_slot}"
        log(f"Installing NBT-DriveStats v{manifest['version']} into {slot_path}...")

        run_ssh(c, f"mkdir -p {plugin_dir} {slot_path} && touch {slot_path}/unproven && rm -f {slot_path}/proven")
        for f in manifest["files"]:
            src = pdir / f["source"]
            dst = f["target"].replace("{slot}", slot_path)
            upload_bytes(c, src.read_bytes(), dst, f["mode"])
            log(f"  -> {dst} ({f['size']} bytes)")

        run_ssh(c, f"rm -f {slot_path}/unproven {rt_dir}/disabled && echo {target_slot} > {rt_dir}/slot && sync")
        log("Install complete! Reboot NBT (e.g. hold volume knob 30 s or let car sleep).")
        log("Drive Stats will appear under Vehicle information -> Drive Stats.")
    finally:
        c.close()


def do_uninstall(host, port, user, password, log=print):
    pdir = payload_root()
    manifest = json.loads((pdir / "manifest.json").read_text(encoding="utf-8"))
    rt_dir = manifest["rt_dir"]
    plugin_dir = manifest["plugin_dir"]

    log(f"Connecting to {user}@{host}:{port}...")
    c = connect_ssh(host, port, user, password)
    try:
        run_ssh(c, f"slay -f -Q nbt_drivestats_svc 2>/dev/null; rm -rf {plugin_dir} {rt_dir}")
        log("Uninstalled NBT-DriveStats completely. Reboot NBT to remove from Vehicle information.")
    finally:
        c.close()


def do_probe(host, port, user, password, log=print):
    pdir = payload_root()
    probe_bin = pdir / "slot" / "nbt_dpf_probe"
    log(f"Connecting to {user}@{host}:{port}...")
    c = connect_ssh(host, port, user, password)
    try:
        upload_bytes(c, probe_bin.read_bytes(), "/fs/ram3/nbt_dpf_probe", "755")
        out, err = run_ssh(c, "/fs/ram3/nbt_dpf_probe 2>&1", timeout=35)
        log(out)
        if err.strip():
            log(err)
    finally:
        c.close()


def run_gui():
    root = tk.Tk()
    root.title("NBT-DriveStats Installer (Fuel History + N47/N57 DPF)")
    root.geometry("640x460")

    frm = ttk.Frame(root, padding=12)
    frm.pack(fill=tk.BOTH, expand=True)

    row = ttk.Frame(frm)
    row.pack(fill=tk.X, pady=4)
    ttk.Label(row, text="NBT IP:").pack(side=tk.LEFT)
    e_host = ttk.Entry(row, width=16); e_host.insert(0, "192.168.16.100"); e_host.pack(side=tk.LEFT, padx=6)
    ttk.Label(row, text="User:").pack(side=tk.LEFT)
    e_user = ttk.Entry(row, width=8); e_user.insert(0, "root"); e_user.pack(side=tk.LEFT, padx=6)
    ttk.Label(row, text="Password:").pack(side=tk.LEFT)
    e_pw = ttk.Entry(row, width=16, show="*"); e_pw.pack(side=tk.LEFT, padx=6)

    box = scrolledtext.ScrolledText(frm, height=18, state=tk.DISABLED)
    box.pack(fill=tk.BOTH, expand=True, pady=8)

    def log(msg):
        def _append():
            box.configure(state=tk.NORMAL)
            box.insert(tk.END, str(msg) + "\n")
            box.see(tk.END)
            box.configure(state=tk.DISABLED)
        root.after(0, _append)

    def start_job(fn):
        def _worker():
            try:
                fn(e_host.get().strip(), 22, e_user.get().strip(), e_pw.get(), log=log)
            except Exception as ex:
                log(f"ERROR: {ex}")
        threading.Thread(target=_worker, daemon=True).start()

    btns = ttk.Frame(frm)
    btns.pack(fill=tk.X)
    ttk.Button(btns, text="Install", command=lambda: start_job(do_install)).pack(side=tk.LEFT, padx=4)
    ttk.Button(btns, text="Probe N47/N57 DPF (Read-Only)", command=lambda: start_job(do_probe)).pack(side=tk.LEFT, padx=4)
    ttk.Button(btns, text="Uninstall", command=lambda: start_job(do_uninstall)).pack(side=tk.RIGHT, padx=4)

    root.mainloop()


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="NBT-DriveStats Installer")
    ap.add_argument("--cli", choices=("install", "uninstall", "probe"))
    ap.add_argument("--host", default="192.168.16.100")
    ap.add_argument("--port", type=int, default=22)
    ap.add_argument("--user", default="root")
    args = ap.parse_args()

    if args.cli:
        pw = getpass.getpass(f"Password for {args.user}@{args.host}: ")
        if args.cli == "install":
            do_install(args.host, args.port, args.user, pw)
        elif args.cli == "uninstall":
            do_uninstall(args.host, args.port, args.user, pw)
        elif args.cli == "probe":
            do_probe(args.host, args.port, args.user, pw)
    else:
        run_gui()

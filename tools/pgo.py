"""Make a profile-guided build: the same emulator, laid out for speed.

    python tools/pgo.py --roms ROMS --disk8 "Mac OS 8.1.img" [--disk7 "System 7.img"]
    python tools/pgo.py --roms ROMS --list      # which machines your files can train

Your ROMs and disk images are only read. Guide: docs/pgo-build.md
"""

import argparse
import os
import shutil
import subprocess
import sys
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = ".exe" if os.name == "nt" else ""
MB = 1024 * 1024

# firmware crc-32
CUDA = {"341S0788": 0xDF6E1B43, "341S0060": 0x0F5E7B4A}

# id, name, processor, rom checksum, firmware, disk, ram in MB, million instructions
MACHINES = [
    ("plus", "Macintosh Plus", "68000", "4D1F8172", None, "disk7", 4, 60),
    ("iici", "Macintosh IIci", "68030", "368CADFE", None, "disk7", 8, 100),
    ("quadra700", "Macintosh Quadra 700", "68040", "420DBFF3", None, "disk8", 20, 200),
    ("pm6100", "Power Macintosh 6100/60", "PowerPC 601", "9FEB69B3", "341S0788", "disk8", 24, 1500),
    ("pm5400", "Power Macintosh 5400/100", "PowerPC 603e", "6F5724C0", "341S0788", "disk8", 32, 1500),
    ("pm7600", "Power Macintosh 7600/120", "PowerPC 604", "9630C68B", "341S0788", "disk8", 32, 4000),
    ("pmg3", "Power Macintosh G3/233", "PowerPC 750", "79D68D63", "341S0060", "disk8", 32, 7000),
]
# its own disk is ide; an image the 68040 machines start from has a scsi driver
SCSI_DISK = {"pmg3"}
DISKS = {"disk7": "a System 7 disk image", "disk8": "a Mac OS 8.1 disk image"}
ROM_SIZES = {128 * 1024, 256 * 1024, 512 * 1024, MB, 2 * MB, 4 * MB}
FIRMWARE_SIZE = 4352


def find_files(folder):
    """roms by their first four bytes, firmware by its crc-32"""
    roms, firmware = {}, {}
    for where, _, names in os.walk(folder):
        for name in sorted(names):
            path = os.path.join(where, name)
            size = os.path.getsize(path)
            if size in ROM_SIZES:
                with open(path, "rb") as f:
                    roms.setdefault(f.read(4).hex().upper(), path)
            elif size == FIRMWARE_SIZE:
                with open(path, "rb") as f:
                    crc = zlib.crc32(f.read())
                for part, wanted in CUDA.items():
                    if crc == wanted:
                        firmware.setdefault(part, path)
    return roms, firmware


def plan(args):
    """each machine, its files and what it lacks"""
    roms, firmware = find_files(args.roms)
    rows = []
    for machine in MACHINES:
        _, _, _, rom, part, disk, _, _ = machine
        lacks = []
        if rom not in roms:
            lacks.append(f"ROM {rom}")
        if part and part not in firmware:
            lacks.append(f"firmware {part}")
        if not getattr(args, disk):
            lacks.append(f"--{disk} ({DISKS[disk]})")
        rows.append((machine, roms.get(rom), firmware.get(part), lacks))
    return rows


def show(args, rows):
    for (_, name, processor, _, _, disk, _, _), _, _, lacks in rows:
        state = "skipped, needs " + ", ".join(lacks) if lacks else f"ready, from {os.path.basename(getattr(args, disk))}"
        print(f"  {name:26} {processor:13} {state}")


def run(*command):
    print("+ " + " ".join(command), flush=True)
    if subprocess.run(command, cwd=ROOT).returncode:
        sys.exit("pgo: that step failed; see above")


def configure(args, mode):
    command = ["cmake", "-S", ROOT, "-B", args.build, "-G", "Ninja", f"-DHAPPYMAC_PGO={mode}", "-DHAPPYMAC_RUNNER=ON"]
    if args.qt:
        command.append(f"-DCMAKE_PREFIX_PATH={args.qt}")
    run(*command)


def train(args, row):
    (machine, name, _, _, _, disk, ram, steps), rom, firmware, _ = row
    image = getattr(args, disk)
    copy = os.path.join(args.build, "training" + os.path.splitext(image)[1])
    shutil.copyfile(image, copy)
    disk_option = ["--disk-extra", "0:" + copy] if machine in SCSI_DISK else ["--disk", copy]
    command = [os.path.join(args.build, "happymac-run" + EXE), "--machine", machine, "--rom", rom,
               "--ram", str(ram * MB), *disk_option, "--instant-disk", "--steps", str(steps * 1_000_000)]
    if firmware:
        command += ["--card", firmware]
    start = time.time()
    result = subprocess.run(command, cwd=args.build, capture_output=True, text=True, errors="replace",
                            stdin=subprocess.DEVNULL)
    os.remove(copy)
    ok = result.returncode == 0
    print(f"  {name}: {'trained' if ok else 'stopped early'}, {time.time() - start:.0f} s", flush=True)
    if not ok:
        print("    " + (result.stderr.strip() or result.stdout.strip()).splitlines()[-1])
    return ok


def main():
    parser = argparse.ArgumentParser(description="Make a profile-guided build of HappyMac.")
    parser.add_argument("--roms", required=True, help="folder with your ROM and firmware dumps, searched whole")
    parser.add_argument("--disk8", help="hard disk image with Mac OS 8.1, for the 68040 and PowerPC machines")
    parser.add_argument("--disk7", help="hard disk image with System 7, for the older machines")
    parser.add_argument("--qt", help="Qt's folder, as given to CMAKE_PREFIX_PATH")
    parser.add_argument("--build", default=os.path.join(ROOT, "build-pgo"), help="build folder (default: build-pgo)")
    parser.add_argument("--list", action="store_true", help="only say which machines can be trained")
    args = parser.parse_args()
    args.build = os.path.abspath(args.build)
    if not os.path.isdir(args.roms):
        sys.exit(f"pgo: {args.roms} is not a folder")
    args.roms = os.path.abspath(args.roms)
    for disk in ("disk8", "disk7"):
        path = getattr(args, disk)
        if path and not os.path.isfile(path):
            sys.exit(f"pgo: {path} is not a file")
        if path:
            setattr(args, disk, os.path.abspath(path))

    rows = plan(args)
    print("Machines:")
    show(args, rows)
    if args.list:
        return
    ready = [row for row in rows if not row[3]]
    if not ready:
        sys.exit("pgo: nothing to train with; see docs/pgo-build.md")

    start = time.time()
    configure(args, "generate")
    # old counts would add to these
    for where, _, names in os.walk(args.build):
        for name in names:
            if name.endswith(".gcda"):
                os.remove(os.path.join(where, name))
    run("cmake", "--build", args.build, "--target", "happymac-run")
    print("Training:")
    trained = sum(train(args, row) for row in ready)
    if not trained:
        sys.exit("pgo: no machine ran, so there is nothing to build from")

    configure(args, "use")
    run("cmake", "--build", args.build, "--target", "portable")
    print(f"Done in {(time.time() - start) / 60:.0f} minutes, {trained} machines trained: "
          f"{os.path.join(args.build, 'HappyMac')}")


if __name__ == "__main__":
    main()

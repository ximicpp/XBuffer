#!/usr/bin/env python3
"""Runs FreeBSD programs from a Linux host in a FreeBSD virtual machine (QEMU).

The machine mounts host directories over virtio-9p at the same paths, so a build tree
and its sources have the same paths inside and out; a small agent in the machine runs the jobs
that `run` drops into a spool directory there. That makes `run` a CTest emulator for
the FreeBSD cross build (cmake/toolchains/freebsd-x86_64.cmake, XBUFFER_FREEBSD_RUNNER).

  tools/freebsd_vm.py start --image FreeBSD-15.0-RELEASE-amd64-ufs.qcow2 --share SRC --share BUILD \\
                            --state BUILD/freebsd-vm
  tools/freebsd_vm.py run --state BUILD/freebsd-vm -- PROGRAM [ARGS...]
  tools/freebsd_vm.py stop --state BUILD/freebsd-vm

--image: an official FreeBSD 15 VM image (download.freebsd.org, VM-IMAGES, *-ufs.qcow2),
left unchanged (the machine writes to an overlay in the state directory). --share (repeatable):
a host directory the machine mounts at the same path; one of them holds the state directory.
Needs qemu-system-x86_64 and qemu-img; without KVM it runs under TCG, several times slower than
native. A job's working directory is the caller's; its output (stdout and stderr together) comes
back on stdout; its exit status is returned; the environment is the machine's. Python 3.8+,
standard library only.
"""
import argparse
import os
import shlex
import socket
import subprocess
import sys
import tempfile
import time

PROMPT = b"root@freebsd:"

AGENT = r"""#!/bin/sh
# Runs each SPOOL/*.job (a shell script) once, in the background; writes .log and .rc.
spool=$1
: > "$spool/agent.ready"
while :; do
    for job in "$spool"/*.job; do
        [ -e "$job" ] || continue
        id=${job%.job}
        mv "$job" "$id.run" 2>/dev/null || continue
        ( /bin/sh "$id.run" > "$id.log" 2>&1; echo $? > "$id.rc.part"; mv "$id.rc.part" "$id.rc" ) &
    done
    sleep 0.1
done
"""


class Console:
    def __init__(self, path, log):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        for _ in range(100):
            try:
                self.sock.connect(path)
                break
            except OSError:
                time.sleep(0.2)
        else:
            sys.exit(f"cannot connect to the serial console at {path}")
        self.buffer = b""
        self.log = log

    def expect(self, marker, timeout):
        deadline = time.time() + timeout
        while marker not in self.buffer:
            if time.time() > deadline:
                sys.exit(f"timed out waiting for {marker!r} on the console (see {self.log.name})")
            self.sock.settimeout(max(0.1, deadline - time.time()))
            try:
                data = self.sock.recv(65536)
            except socket.timeout:
                continue
            if not data:
                sys.exit("the virtual machine closed its console")
            self.log.write(data)
            self.log.flush()
            self.buffer += data
        self.buffer = self.buffer[self.buffer.index(marker) + len(marker):]

    def type(self, text):
        # The loader and getty drop characters sent faster than they echo.
        for ch in text.encode():
            self.sock.sendall(bytes([ch]))
            time.sleep(0.05)


def start(args):
    state = os.path.abspath(args.state)
    shares = [os.path.abspath(s) for s in args.share]
    if not any(os.path.commonpath([state, s]) == s for s in shares):
        sys.exit("--state must be inside a --share (the machine reads its spool there)")
    spool = os.path.join(state, "spool")
    os.makedirs(spool, exist_ok=True)
    for name in os.listdir(spool):
        os.unlink(os.path.join(spool, name))
    overlay = os.path.join(state, "disk.qcow2")
    if os.path.exists(overlay):
        os.unlink(overlay)
    subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", "-F", "qcow2", "-b",
                    os.path.abspath(args.image), overlay, "20G"], check=True)
    with open(os.path.join(state, "agent.sh"), "w") as f:
        f.write(AGENT)
    console = os.path.join(state, "console.sock")
    # SeaBIOS shows the VGA text screen (the loader's menu) on the serial port at 0x3f8,
    # as QEMU's -nographic asks it to; this machine runs detached, without -nographic.
    sercon = os.path.join(state, "sercon-port")
    with open(sercon, "wb") as f:
        f.write((0x3F8).to_bytes(2, "little"))
    accel = "kvm" if os.access("/dev/kvm", os.W_OK) else "tcg,thread=multi"
    cpu = "host" if accel == "kvm" else "Haswell-noTSX-IBRS"
    subprocess.run([
        "qemu-system-x86_64", "-machine", "q35", "-accel", accel, "-cpu", cpu,
        "-smp", str(args.cpus), "-m", args.memory, "-display", "none", "-daemonize",
        "-pidfile", os.path.join(state, "qemu.pid"),
        "-chardev", f"socket,id=console,path={console},server=on,wait=off,"
                    f"logfile={os.path.join(state, 'serial.log')}",
        "-serial", "chardev:console", "-fw_cfg", f"name=etc/sercon-port,file={sercon}",
        "-drive", f"file={overlay},if=virtio",
        "-netdev", "user,id=n0", "-device", "virtio-net,netdev=n0",
    ] + [arg for i, s in enumerate(shares) for arg in
         ("-virtfs", f"local,path={s},mount_tag=share{i},security_model=none,id=share{i}")], check=True)
    with open(os.path.join(state, "console.log"), "wb") as log:
        c = Console(console, log)
        # The image's loader prints to the serial port but boots the kernel on the video console.
        c.expect(b"Autoboot in", 300)
        c.type("3")
        c.expect(b"OK ", 60)
        c.type("set console=comconsole\r")
        c.expect(b"OK ", 60)
        c.type("boot\r")
        c.expect(b"login:", 1800)
        c.type("root\r")
        c.expect(PROMPT, 120)
        # One short command per prompt: characters typed while the kernel prints (the 9p
        # driver attaching) can be lost.
        quoted = shlex.quote
        c.type("kldload -n virtio_p9fs\r")
        c.expect(PROMPT, 120)
        for i, s in enumerate(shares):
            c.type(f"mkdir -p {quoted(s)} && mount -t p9fs share{i} {quoted(s)}\r")
            c.expect(PROMPT, 120)
        c.type(f"daemon -f /bin/sh {quoted(os.path.join(state, 'agent.sh'))} {quoted(spool)}\r")
        ready = os.path.join(spool, "agent.ready")
        deadline = time.time() + 300
        while not os.path.exists(ready):
            if time.time() > deadline:
                sys.exit("the agent did not start (see console.log)")
            time.sleep(0.5)
    print(f"FreeBSD machine ready; jobs go through {spool}")


def run(args):
    if not args.command:
        sys.exit("run needs a command after --")
    spool = os.path.join(os.path.abspath(args.state), "spool")
    fd, path = tempfile.mkstemp(dir=spool, suffix=".tmp")
    stem = path[:-len(".tmp")]
    with os.fdopen(fd, "w") as f:
        f.write(f"cd {shlex.quote(os.getcwd())} || exit 125\n")
        f.write("exec " + " ".join(shlex.quote(a) for a in args.command) + "\n")
    os.rename(path, stem + ".job")
    rc_path = stem + ".rc"
    try:
        while not os.path.exists(rc_path):
            time.sleep(0.05)
        with open(stem + ".log", "rb") as f:
            sys.stdout.buffer.write(f.read())
        sys.stdout.flush()
        with open(rc_path) as f:
            rc = int(f.read().strip() or "125")
    finally:
        for suffix in (".job", ".run", ".log", ".rc"):
            try:
                os.unlink(stem + suffix)
            except FileNotFoundError:
                pass
    # sh reports death by signal N as 128 + N; CTest reads it as a failure either way.
    sys.exit(rc)


def stop(args):
    pidfile = os.path.join(os.path.abspath(args.state), "qemu.pid")
    try:
        with open(pidfile) as f:
            os.kill(int(f.read().strip()), 15)
    except (FileNotFoundError, ProcessLookupError):
        pass


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="action", required=True)
    p = sub.add_parser("start")
    p.add_argument("--image", required=True)
    p.add_argument("--share", required=True, action="append")
    p.add_argument("--state", required=True)
    p.add_argument("--cpus", type=int, default=os.cpu_count() or 2)
    p.add_argument("--memory", default="6G")
    p = sub.add_parser("run")
    p.add_argument("--state", required=True)
    p.add_argument("command", nargs=argparse.REMAINDER)
    p = sub.add_parser("stop")
    p.add_argument("--state", required=True)
    args = parser.parse_args()
    if args.action == "run" and args.command[:1] == ["--"]:
        args.command = args.command[1:]
    {"start": start, "run": run, "stop": stop}[args.action](args)


if __name__ == "__main__":
    main()

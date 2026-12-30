#!/usr/bin/env python3
"""Stands in for ssh in the tests: runs the command on this computer, with NIB_FAKE_HOME as the home folder.

The name of the host says what happens: "asks" wants the password "open sesame", "new" asks whether the host is the right one,
"noshell" wants the password too and has no sh, "gone" cannot be reached, and "slow" is 40 ms away in each direction. A file named "cut" in the home folder ends the connection,
and while there is something in one named "down", there is no new one.
"""
import os, queue, subprocess, sys, threading, time

args = sys.argv[1:]
if args == ["-V"]:
    print(os.environ.get("NIB_FAKE_VERSION", "OpenSSH_9.9p2, LibreSSL 3.3.6"), file=sys.stderr)
    sys.exit(0)
batch = "BatchMode=yes" in args
at = args.index("--")
host, command = args[at + 1], args[at + 2]
log = args[args.index("-E") + 1]
home = os.environ["NIB_FAKE_HOME"]


def fail(text):
    with open(log, "a", encoding="utf-8") as f:
        f.write(text + "\r\n")
    sys.exit(255)


def ask(text):
    if batch:
        return None
    r = subprocess.run([os.environ["SSH_ASKPASS"], text], stdout=subprocess.PIPE)
    return r.stdout.decode().rstrip("\r\n") if r.returncode == 0 else None


down = os.path.join(home, "down")
if os.path.exists(down) and os.path.getsize(down):
    fail(f"ssh: connect to host {host} port 22: Connection refused")
if host == "gone":
    fail("ssh: Could not resolve hostname gone: nodename nor servname provided, or not known")
if host in ("asks", "noshell") and ask(f"me@{host}'s password: ") != "open sesame":
    fail(f"me@{host}: Permission denied (publickey,password).")
if host == "new" and ask("The authenticity of host 'new (10.0.0.1)' can't be established.\nED25519 key fingerprint is SHA256:abc.\nAre you sure you want to continue connecting (yes/no/[fingerprint])? ") != "yes":
    fail("Host key verification failed.")

if host == "noshell":
    print("this computer knows no such command")
    sys.exit(1)

env = {k: v for k, v in os.environ.items() if not k.startswith(("NIB_", "SSH_"))}
env.update(HOME=home, USERPROFILE=home, ZDOTDIR=home)
if os.name == "nt":
    if command.startswith("exec "):
        print("'exec' is not recognized as an internal or external command")
        sys.exit(1)
    shell = command
else:
    shell = [os.environ.get("NIB_FAKE_SHELL", "/bin/sh"), "-c", command]  # the usual shell of the person over there
slow = host == "slow"
child = subprocess.Popen(shell, env=env, cwd=home, stdin=subprocess.PIPE if slow else None, stdout=subprocess.PIPE if slow else None)


def carry(source, to):
    line = queue.Queue()

    def late():
        while True:
            when, data = line.get()
            time.sleep(max(0, when - time.monotonic()))
            if not data:
                return to.close()
            to.write(data)
            to.flush()

    t = threading.Thread(target=late, daemon=True)
    t.start()
    while True:
        try:
            data = os.read(source, 1 << 16)
        except OSError:
            data = b""
        line.put((time.monotonic() + 0.04, data))
        if not data:
            return t.join()


if slow:
    threading.Thread(target=carry, args=(0, child.stdin), daemon=True).start()
    back = threading.Thread(target=carry, args=(child.stdout.fileno(), sys.stdout.buffer), daemon=True)
    back.start()
while child.poll() is None:
    if os.path.exists(os.path.join(home, "cut")):
        if os.name == "nt":  # with the helper, which PowerShell started
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(child.pid)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        else:
            child.kill()
        os.remove(os.path.join(home, "cut"))
        fail("Connection to box closed by remote host.")
    time.sleep(0.03)
if slow:
    back.join(2)
os._exit(child.returncode & 255)

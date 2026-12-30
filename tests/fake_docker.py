#!/usr/bin/env python3
"""Stands in for docker in the tests: containers are entries in docker.json, and what runs in them runs on this computer,
with NIB_FAKE_HOME as the home folder. A file named "cut" there ends the connections.

The image "bad" does not start, "far" has to be pulled first, and "made" says who works in it.
"""
import json, os, shutil, subprocess, sys, time

args = sys.argv[1:]
home = os.environ["NIB_FAKE_HOME"]
store = os.path.join(home, "docker.json")
try:
    with open(store, encoding="utf-8") as f:
        now = json.load(f)
except OSError:
    now = {"boxes": {"web": {"image": "nginx", "state": "running"}, "old": {"image": "debian", "state": "exited"}}, "images": ["debian:stable", "bad", "made"], "said": []}


def save():
    with open(store, "w", encoding="utf-8") as f:
        json.dump(now, f, indent=1)


def fail(text, code=1):
    save()
    print(text, file=sys.stderr)
    sys.exit(code)


def box(name):
    if name not in now["boxes"]:
        fail(f"Error response from daemon: No such container: {name}")
    return now["boxes"][name]


def options(a, flags=()):
    """[(name, value)], and what comes after them"""
    r = []
    while a and a[0].startswith("-"):
        if a[0] in flags:
            r.append((a.pop(0), ""))
        else:
            r.append((a.pop(0), a.pop(0)))
    return r, a


now["said"].append(args)
command, rest = args[0], args[1:]
if command == "ps":
    for n, b in now["boxes"].items():
        print(n, b["image"], b["state"], "Up 2 hours" if b["state"] == "running" else "Exited (0) 3 days ago", sep="\t")
elif command == "images":
    print("\n".join(now["images"] + ["<none>:<none>"]))
elif command == "inspect":
    b = box(rest[-1]) if rest[-1] in now["boxes"] else None
    if not b:
        fail(f"Error: No such container: {rest[-1]}")
    print(json.dumps(b["state"]))
    print(json.dumps({"Env": ["PATH=/usr/bin", "LEVEL=3"] + b.get("env", []), "Labels": b.get("labels"), "WorkingDir": b.get("dir", ""), "User": ""}))
elif command == "image":
    if rest[-1] not in now["images"]:
        fail(f"Error: No such image: {rest[-1]}")
    print('[{"remoteUser": "dev", "remoteEnv": {"MORE": "${containerEnv:LEVEL}4"}}]' if rest[-1] == "made" else "")
elif command == "pull":
    if rest[-1] != "far":
        fail(f"Error response from daemon: pull access denied for {rest[-1]}")
    now["images"].append("far")
    print("Downloaded newer image for far")
elif command == "build":
    o, a = options(rest)
    with open(dict(o)["-f"], encoding="utf-8") as f:
        if "broken" in f.read():
            print("Step 1/2 : FROM debian", flush=True)
            fail("ERROR: failed to build: no such thing")
    now["images"].append(dict(o)["-t"])
elif command == "run":
    o, a = options(rest, ("-d", "--init"))
    name = dict(o)["--name"]
    if a[0] == "bad":
        fail("docker: Error response from daemon: driver failed: port is already allocated", 125)
    now["boxes"][name] = {"image": a[0], "state": "running", "labels": dict(v.split("=", 1) for k, v in o if k == "--label"), "env": [v for k, v in o if k == "-e"], "dir": dict(o).get("-w", "")}
    print("0123456789ab")
elif command in ("start", "stop"):
    box(rest[-1])["state"] = "running" if command == "start" else "exited"
elif command == "rm":
    box(rest[-1])
    del now["boxes"][rest[-1]]
elif command == "compose":
    o, a = options(rest)
    name = dict(o)["-p"]
    if a[0] == "up":
        with open([v for k, v in o if k == "-f"][-1], encoding="utf-8") as f:
            service = next(iter(json.load(f)["services"].values()))
        now["boxes"][service["container_name"]] = {"image": "composed", "state": "running", "labels": service["labels"]}
    else:
        box(name)["state"] = "running" if a[0] == "start" else "exited"
elif command == "exec":
    o, a = options(rest, ("-i",))
    b = box(a[0])
    if b["state"] != "running":
        fail(f"Error response from daemon: container {a[0]} is not running")
    save()
    env = {k: v for k, v in os.environ.items() if not k.startswith(("NIB_", "SSH_"))}
    env.update(HOME=home, USERPROFILE=home, ZDOTDIR=home, BOX=a[0], BOX_USER=dict(o).get("-u", "root"))
    env.update(v.split("=", 1) for k, v in o if k == "-e")
    run = a[1:]
    if run[0] in ("sh", "/bin/sh"):
        near = os.path.join(os.environ.get("ProgramFiles", ""), "Git", "usr", "bin", "sh.exe")
        run[0] = near if os.name == "nt" and os.path.exists(near) else shutil.which("sh")
        if os.name == "nt":
            env["PATH"] = os.path.dirname(run[0]) + os.pathsep + env["PATH"]
    child = subprocess.Popen(run, env=env, cwd=dict(o).get("-w", home))
    while child.poll() is None:
        if "-i" in dict(o) and os.path.exists(os.path.join(home, "cut")):
            if os.name == "nt":
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(child.pid)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            else:
                child.kill()
            os.remove(os.path.join(home, "cut"))
        time.sleep(0.03)
    sys.exit(child.returncode & 255)
else:
    fail(f"docker: '{command}' is not a docker command")
save()

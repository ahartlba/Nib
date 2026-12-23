"""Runs the cells of one notebook for Nib, through the Jupyter kernel of the Python that runs this file.

Nib sends one JSON object per line and gets events back the same way. Usage: kernel.py FOLDER LANGUAGE KERNELNAME
"""
import importlib.util
import json
import os
import queue
import shutil
import sys
import sysconfig
import threading

# The kernel inherits the standard streams. Its output must not end up between the events.
events = os.fdopen(os.dup(1), "w", encoding="utf-8", newline="\n")
os.dup2(os.open(os.devnull, os.O_WRONLY), 1)


def say(event, **more):
    events.write(json.dumps({"event": event, **more}) + "\n")
    events.flush()


def install_command():
    """What adds ipykernel to this Python, or to a new environment where this one must stay as it is."""
    windows = os.name == "nt"

    def quoted(path):
        return path if " " not in path else ('& "%s"' if windows else '"%s"') % path

    managed = sys.prefix == sys.base_prefix and os.path.exists(os.path.join(sysconfig.get_path("stdlib"), "EXTERNALLY-MANAGED"))
    then = "; " if windows else " && "
    if managed:
        inside = ".venv\\Scripts\\python.exe" if windows else ".venv/bin/python"
        return quoted(sys.executable) + " -m venv .venv" + then + inside + " -m pip install ipykernel"
    if not importlib.util.find_spec("pip") and shutil.which("uv"):
        return "uv pip install --python " + quoted(sys.executable).lstrip("& ") + " ipykernel"
    return quoted(sys.executable) + " -m pip install ipykernel"


def start(folder, language, name):
    from jupyter_client.kernelspec import KernelSpec, KernelSpecManager
    from jupyter_client.manager import KernelManager

    class ThisPython(KernelSpecManager):
        def get_kernel_spec(self, kernel_name):
            return KernelSpec(argv=[sys.executable, "-m", "ipykernel_launcher", "-f", "{connection_file}"], display_name="Python 3", language="python")

    if language == "python":
        importlib.import_module("ipykernel")
        manager = KernelManager(kernel_name="python3", kernel_spec_manager=ThisPython())
    else:
        manager = KernelManager(kernel_name=name)
    manager.start_kernel(cwd=folder)
    return manager


class Session:
    def __init__(self, manager):
        self.manager = manager
        self.client = manager.client()
        self.client.start_channels()
        self.client.wait_for_ready(timeout=60)
        self.orders = queue.Queue()
        self.cells = {}  # message id -> cell, also for output that threads write later
        self.current = None
        self.replied = self.idle = False
        self.failed = False

    def read_orders(self):
        for line in sys.stdin.buffer:
            try:
                self.orders.put(json.loads(line))
            except ValueError:
                pass
        self.orders.put({"op": "quit"})

    def run(self):
        threading.Thread(target=self.read_orders, daemon=True).start()
        quiet = 0
        while True:
            try:
                order = self.orders.get(timeout=0.001 if self.current else 0.2)
            except queue.Empty:
                order = None
            if order and order["op"] == "quit":
                return
            if order:
                self.obey(order)
            if self.output(0.05 if self.current else 0):
                quiet = 0
                while self.output(0):
                    pass
            else:
                quiet += 1
            if self.current:
                self.replies()
            if quiet >= 10:
                quiet = 0
                if not self.manager.is_alive():
                    say("died")
                    return

    def obey(self, order):
        if order["op"] == "run":
            self.replied = self.idle = self.failed = False
            self.current = self.client.execute(order["code"], allow_stdin=True)
            self.cells[self.current] = order["cell"]
        elif order["op"] == "interrupt":
            self.manager.interrupt_kernel()
        elif order["op"] == "input":
            self.client.input(order["value"])

    def replies(self):
        try:
            message = self.client.get_stdin_msg(timeout=0)
            if message["header"]["msg_type"] == "input_request":
                say("input", prompt=message["content"]["prompt"], password=message["content"]["password"])
        except queue.Empty:
            pass
        try:
            message = self.client.get_shell_msg(timeout=0)
            if message["parent_header"].get("msg_id") == self.current:
                self.replied = True
                self.failed = message["content"].get("status") != "ok"
        except queue.Empty:
            pass
        if self.replied and self.idle:
            cell, self.current = self.cells[self.current], None
            say("done", cell=cell, ok=not self.failed)

    def output(self, wait):
        try:
            message = self.client.get_iopub_msg(timeout=wait)
        except queue.Empty:
            return False
        parent = message["parent_header"].get("msg_id")
        kind, content = message["header"]["msg_type"], message["content"]
        cell = self.cells.get(parent)
        if cell is None:
            return True
        if kind == "status":
            if content["execution_state"] == "idle" and parent == self.current:
                self.idle = True
        elif kind == "execute_input":
            say("count", cell=cell, count=content["execution_count"])
        elif kind == "stream":
            say("output", cell=cell, output={"name": content["name"], "output_type": "stream", "text": content["text"]})
        elif kind in ("display_data", "execute_result"):
            output = {"data": content["data"], "metadata": content["metadata"], "output_type": kind}
            if kind == "execute_result":
                output["execution_count"] = content["execution_count"]
            say("output", cell=cell, output=output, display=content.get("transient", {}).get("display_id"))
        elif kind == "update_display_data":
            say("update", display=content.get("transient", {}).get("display_id"), data=content["data"], metadata=content["metadata"])
        elif kind == "error":
            say("output", cell=cell, output={"ename": content["ename"], "evalue": content["evalue"], "output_type": "error", "traceback": content["traceback"]})
        elif kind == "clear_output":
            say("clear", cell=cell, wait=content["wait"])
        return True


def main():
    folder, language, name = sys.argv[1:4]
    version = "%d.%d.%d" % sys.version_info[:3]
    try:
        manager = start(folder, language, name)
    except ImportError as e:
        # A package that is there but broken is a different problem than one that is not there.
        if isinstance(e, ModuleNotFoundError) and (e.name or "").split(".")[0] in ("jupyter_client", "ipykernel"):
            say("missing", python=sys.executable, install=install_command())
        else:
            say("failed", why=str(e))
        return
    except Exception as e:
        say("failed", why=str(e) or type(e).__name__)
        return
    try:
        session = Session(manager)
        say("ready", version=version)
        session.run()
    except Exception as e:
        say("failed", why=str(e) or type(e).__name__)
    finally:
        manager.shutdown_kernel(now=True)


if __name__ == "__main__":
    main()

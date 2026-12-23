import ast
import ctypes
import os
import queue
import threading
import traceback


class Writer:
    def __init__(self, kernel, name):
        self.kernel, self.name = kernel, name

    def write(self, text):
        self.kernel.publish("stream", {"name": self.name, "text": text})

    def flush(self):
        pass


class KernelManager:
    def __init__(self, kernel_name="", kernel_spec_manager=None):
        self.iopub, self.shell, self.stdin, self.answers = (queue.Queue() for _ in range(4))
        self.requests = queue.Queue()
        self.alive, self.count, self.parent = False, 0, None
        self.names = {"__name__": "__main__", "input": self.ask, "display": self.display, "update": self.update, "clear_output": self.clear, "die": self.die}

    # What the manager offers
    def start_kernel(self, cwd=None):
        os.chdir(cwd)
        self.alive = True
        self.thread = threading.Thread(target=self.work, daemon=True)
        self.thread.start()

    def client(self):
        return self

    def is_alive(self):
        return self.alive

    def interrupt_kernel(self):
        ctypes.pythonapi.PyThreadState_SetAsyncExc(ctypes.c_ulong(self.thread.ident), ctypes.py_object(KeyboardInterrupt))

    def shutdown_kernel(self, now=False):
        self.alive = False

    # What the client offers
    def start_channels(self):
        pass

    def wait_for_ready(self, timeout=None):
        pass

    def execute(self, code, allow_stdin=True):
        self.count += 1
        self.requests.put((str(self.count), code))
        return str(self.count)

    def input(self, value):
        self.answers.put(value)

    @staticmethod
    def take(source, timeout):
        return source.get(timeout=timeout) if timeout else source.get_nowait()

    def get_iopub_msg(self, timeout=None):
        return self.take(self.iopub, timeout)

    def get_shell_msg(self, timeout=None):
        return self.take(self.shell, timeout)

    def get_stdin_msg(self, timeout=None):
        return self.take(self.stdin, timeout)

    # What cells can call
    def ask(self, prompt=""):
        self.stdin.put(self.message("input_request", {"prompt": prompt, "password": False}))
        return self.answers.get()

    def display(self, data, display_id=None):
        self.publish("display_data", {"data": data, "metadata": {}, "transient": {"display_id": display_id}})

    def update(self, data, display_id):
        self.publish("update_display_data", {"data": data, "metadata": {}, "transient": {"display_id": display_id}})

    def clear(self, wait=False):
        self.publish("clear_output", {"wait": wait})

    def die(self):
        self.alive = False
        threading.Event().wait()

    # The kernel itself
    def message(self, kind, content):
        return {"header": {"msg_type": kind}, "parent_header": {"msg_id": self.parent}, "content": content}

    def publish(self, kind, content):
        self.iopub.put(self.message(kind, content))

    def work(self):
        while True:
            self.parent, code = self.requests.get()
            count = int(self.parent)
            self.publish("status", {"execution_state": "busy"})
            self.publish("execute_input", {"execution_count": count, "code": code})
            status = "ok"
            try:
                # Not sys.stdout: kernel.py runs in the same process here.
                out, err = Writer(self, "stdout"), Writer(self, "stderr")
                self.names["print"] = lambda *a, end="\n", file=None: (err if file == "err" else out).write(" ".join(map(str, a)) + end)
                tree = ast.parse(code)
                last = tree.body.pop() if tree.body and isinstance(tree.body[-1], ast.Expr) else None
                exec(compile(tree, "<cell>", "exec"), self.names)
                value = eval(compile(ast.Expression(last.value), "<cell>", "eval"), self.names) if last else None
                if value is not None:
                    data = {"text/plain": repr(value)}
                    if hasattr(value, "html"):
                        data["text/html"] = value.html
                    self.publish("execute_result", {"data": data, "metadata": {}, "execution_count": count})
            except BaseException as e:
                status = "error"
                lines = ["\x1b[0;31m" + "-" * 40 + "\x1b[0m"] + traceback.format_exc().rstrip().split("\n")[3:-1]
                lines.append("\x1b[0;31m%s\x1b[0m: %s" % (type(e).__name__, e))
                self.publish("error", {"ename": type(e).__name__, "evalue": str(e), "traceback": lines})
            self.shell.put({"header": {"msg_type": "execute_reply"}, "parent_header": {"msg_id": self.parent}, "content": {"status": status}})
            self.publish("status", {"execution_state": "idle"})

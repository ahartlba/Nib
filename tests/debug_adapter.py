"""Plays a debugger for the tests: it "runs" a file by going through its lines, and stops at breakpoints."""
import json, sys

lines, stops, at, seq, path = [], {}, 0, 0, ""


def send(kind, **more):
    global seq
    seq += 1
    data = json.dumps({"seq": seq, "type": kind, **more}).encode()
    sys.stdout.buffer.write(b"Content-Length: %d\r\n\r\n" % len(data) + data)
    sys.stdout.buffer.flush()


def event(name, **body):
    send("event", event=name, body=body)


def go(first):
    """Runs on to the next breakpoint."""
    global at
    for n in range(first, len(lines) + 1):
        condition = stops.get(n, None)
        if condition is not None and condition != "never":
            at = n
            return event("stopped", reason="breakpoint", threadId=1, allThreadsStopped=True)
    event("output", category="stdout", output="all done\n")
    event("exited", exitCode=0)
    event("terminated")


while True:
    size = 0
    while (head := sys.stdin.buffer.readline().strip()):
        if head.lower().startswith(b"content-length:"):
            size = int(head.split(b":")[1])
    if not size:
        break
    m = json.loads(sys.stdin.buffer.read(size))
    command, args = m["command"], m.get("arguments", {})
    body, then, ok = {}, None, True
    if command == "initialize":
        body = {"exceptionBreakpointFilters": [{"filter": "raised", "label": "Raised Exceptions", "default": False}]}
    elif command == "launch":
        path = args["program"]
        lines = open(path, encoding="utf-8").read().split("\n")
        then = lambda: event("initialized")
    elif command == "setBreakpoints" and args["source"]["path"] == path:
        stops = {b["line"]: b.get("condition", "") for b in args["breakpoints"]}
        body = {"breakpoints": [{"verified": b["line"] <= len(lines), "line": b["line"]} for b in args["breakpoints"]]}
    elif command == "configurationDone":
        event("output", category="stdout", output="started\n")
        then = lambda: go(1)
    elif command == "threads":
        body = {"threads": [{"id": 1, "name": "main"}]}
    elif command == "stackTrace":
        body = {"stackFrames": [{"id": 7, "name": "inner", "line": at, "column": 1, "source": {"path": path}}, {"id": 8, "name": "outer", "line": 1, "column": 1, "source": {"path": path}}]}
    elif command == "scopes":
        body = {"scopes": [{"name": "Locals", "variablesReference": args["frameId"], "expensive": False}, {"name": "Globals", "variablesReference": 90, "expensive": True}]}
    elif command == "variables":
        ref = args["variablesReference"]
        body = {"variables": [{"name": "first", "value": "1", "type": "int", "variablesReference": 0}] if ref == 70 else [
            {"name": "line", "value": str(at), "type": "int", "variablesReference": 0}, {"name": "items", "value": "[1]", "type": "list", "variablesReference": 70}]}
    elif command == "evaluate":
        ok = args["expression"] != "bad"
        body = {"result": args["expression"] + " is 42", "type": "int", "variablesReference": 0} if ok else {"error": {"format": "no such name"}}
    elif command in ("next", "stepIn", "stepOut"):
        event("continued", threadId=1)
        at += 1
        then = lambda: event("stopped", reason="step", threadId=1)
    elif command == "continue":
        then = lambda: go(at + 1)
    send("response", request_seq=m["seq"], command=command, success=ok, body=body)
    if then:
        then()
    if command == "disconnect":
        event("terminated")
        break

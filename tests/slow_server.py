"""A language server that answers like clangd before it has read the headers: at first with guesses."""
import json
import sys

read, write = sys.stdin.buffer, sys.stdout.buffer
asked = 0
while True:
    size = 0
    while line := read.readline().strip():
        if line.lower().startswith(b"content-length:"):
            size = int(line.split(b":")[1])
    if not size:
        break
    m = json.loads(read.read(size))
    if "id" not in m or "method" not in m:
        if m.get("method") == "exit":
            break
        continue
    result = None
    if m["method"] == "initialize":
        result = {"capabilities": {"textDocumentSync": 2, "completionProvider": {"triggerCharacters": ["."]}}}
    elif m["method"] == "textDocument/completion":
        asked += 1
        # Names the index knows, with and without plain words, then the members.
        guesses = {1: [("Mesh", 7), ("main", 3), ("value", 1)], 2: [("Mesh", 7), ("twice", 3)]}
        names = guesses.get(asked, [("sides", 5), ("size", 2)])
        result = {"isIncomplete": asked in guesses, "items": [{"label": n, "kind": k} for n, k in names]}
    body = json.dumps({"jsonrpc": "2.0", "id": m["id"], "result": result}).encode()
    write.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
    write.flush()

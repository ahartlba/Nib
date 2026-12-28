"""A language server with parameters, fixes, snippets and symbols, always the same ones."""
import json
import sys

read, write = sys.stdin.buffer, sys.stdout.buffer
text = {}


def send(m):
    body = json.dumps({"jsonrpc": "2.0", **m}).encode()
    write.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
    write.flush()


def before(p):
    lines = text[p["textDocument"]["uri"]].split("\n")
    return lines[p["position"]["line"]][: p["position"]["character"]]


def edit(uri, line, a, b, new):
    return {"changes": {uri: [{"range": {"start": {"line": line, "character": a}, "end": {"line": line, "character": b}}, "newText": new}]}}


while True:
    size = 0
    while line := read.readline().strip():
        if line.lower().startswith(b"content-length:"):
            size = int(line.split(b":")[1])
    if not size:
        break
    m = json.loads(read.read(size))
    method, p = m.get("method"), m.get("params") or {}
    if method == "exit":
        break
    if method in ("textDocument/didOpen", "textDocument/didChange"):
        d = p["textDocument"]
        if method.endswith("Open"):
            text[d["uri"]] = d["text"]
        for c in p.get("contentChanges", []):
            if "range" not in c:
                text[d["uri"]] = c["text"]
                continue
            lines = text[d["uri"]].split("\n")
            at = lambda q: sum(len(x) + 1 for x in lines[: q["line"]]) + q["character"]
            t = text[d["uri"]]
            text[d["uri"]] = t[: at(c["range"]["start"])] + c["text"] + t[at(c["range"]["end"]):]
        found = [{"range": {"start": {"line": i, "character": s.index("wrng")}, "end": {"line": i, "character": s.index("wrng") + 4}}, "severity": 1, "message": "No such word", "data": {"line": i}} for i, s in enumerate(text[d["uri"]].split("\n")) if "wrng" in s]
        send({"method": "textDocument/publishDiagnostics", "params": {"uri": d["uri"], "version": d.get("version"), "diagnostics": found}})
    if "id" not in m or not method:
        continue
    result = None
    if method == "initialize":
        result = {"capabilities": {"textDocumentSync": 2, "completionProvider": {"triggerCharacters": ["."]}, "signatureHelpProvider": {"triggerCharacters": ["(", ","]},
                                   "codeActionProvider": {"resolveProvider": True}, "workspaceSymbolProvider": True, "executeCommandProvider": {"commands": ["shout"]}}}
    elif method == "textDocument/signatureHelp":
        s = before(p)
        call = s[s.rfind("("):] if "(" in s and ")" not in s[s.rfind("("):] else None
        if call is not None:
            label = "area(int width, int height)"
            result = {"activeSignature": 0, "activeParameter": call.count(","), "signatures": [
                {"label": label, "documentation": "The size of a rectangle.", "parameters": [{"label": [5, 14]}, {"label": [16, 26]}]},
                {"label": "area(double radius)", "parameters": [{"label": "double radius"}]}]}
    elif method == "textDocument/completion":
        result = {"isIncomplete": False, "items": [{"label": "fill(what, where)", "filterText": "fill", "kind": 3, "insertTextFormat": 2, "insertText": "fill(${1:what}, ${2|left,right|})$0"}]}
    elif method == "textDocument/codeAction":
        uri = p["textDocument"]["uri"]
        only = p["context"].get("only")
        if only:
            result = [{"title": "Sort", "kind": only[0], "edit": edit(uri, 0, 0, 0, "sorted\n")}]
        else:
            result = [{"title": "Shout", "kind": "refactor", "command": {"title": "", "command": "shout", "arguments": [uri, p["range"]["start"]["line"]]}},
                      {"title": "Whole file", "kind": "source.fixAll", "edit": edit(uri, 0, 0, 0, "no")}]
            # Only for what it reported itself, given back complete
            result += [{"title": "Write wrong", "kind": "quickfix", "isPreferred": True, "data": [uri, g["data"]["line"], g["range"]["start"]["character"]]} for g in p["context"]["diagnostics"]]
    elif method == "codeAction/resolve":
        uri, line, at = p["data"]
        result = {**p, "edit": edit(uri, line, at, at + 4, "wrong")}
    elif method == "workspace/executeCommand":
        uri, line = p["arguments"]
        send({"id": 9000, "method": "workspace/applyEdit", "params": {"edit": edit(uri, line, 0, 0, "HEY ")}})
    elif method == "workspace/symbol":
        uri = next(iter(text))
        result = [{"name": n, "kind": 12, "containerName": "shapes", "location": {"uri": uri, "range": {"start": {"line": l, "character": 2}, "end": {"line": l, "character": 4}}}} for n, l in (("area", 1), ("arena", 2), ("volume", 3)) if p["query"][:1] in n]
    send({"id": m["id"], "result": result})

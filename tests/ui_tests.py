#!/usr/bin/env python3
"""Drives the real app without a window. Every scenario gets its own project, settings and process.

Usage: ui_tests.py path/to/Nib [--shots DIR] [--part 1/3] [--repeat 20] [scenario...]
"""
import base64, concurrent.futures, json, math, os, pathlib, shutil, struct, subprocess, sys, tempfile, time, zlib

WINDOWS = os.name == "nt"
CTRL = sys.platform != "darwin" or "NIB_CTRL" in os.environ  # shortcuts with Ctrl, as on Windows and Linux
REAL_MAC = sys.platform == "darwin"
SLOW = WINDOWS or "CI" in os.environ  # GitHub's machines

CPP = '''#include "mesh.h"
#include <cstdio>

int twice(int value) {
    return value * 2;
}

int main() {
    Mesh m;
    int a = twice(21);
    printf("%d %d\\n", a, twice(2));
    return 0;
}
'''
MESH = "#pragma once\nstruct Mesh {\n    int size() const { return 3; }\n    int sides = 0;\n};\n"
PY = '''import os
from dataclasses import dataclass


@dataclass
class Step:
    name: str
    seconds: float


def total(steps: list[Step]) -> float:
    return sum(s.seconds for s in steps)


count: int = total([])
'''
TEX = r'''\documentclass{article}
\usepackage[utf8]{inputenc}
\usepackage{amsmath,amssymb,pgfplots}\pgfplotsset{compat=1.18}
\newcommand{\R}{\mathbb{R}}
\begin{document}
\section{Intro}\label{sec:intro}
Inline $x^2 + \alpha$ and "quotes". % a note
\begin{equation}
  E = mc^2 + \sum_{i=1}^{10} \frac{x_i}{2}
\end{equation}


\bibliography{refs}
\end{document}
'''
PLOTS = r'''% Included by main.tex, whose preamble defines \R
\begin{align}
  f \colon \R &\to \R, \label{eq:f} \\
  x &\mapsto \int_0^x \frac{\sin t}{t} \, dt
\end{align}

\begin{tikzpicture}
  \begin{axis}[xlabel=$x$, ylabel=$f(x)$, grid=major]
    \addplot[blue, thick, domain=-3:3, samples=60] {x^3 - 4*x};
  \end{axis}
\end{tikzpicture}
Broken $x + \nosuch$ here
\includegraphics{nope}
'''
BIB = '''@book{knuth,
  author = {Donald Knuth},
  title = "The {TeX}book",
  year = 1984
}
@misc{knuth, note = {again}}
'''
SVG = '''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 120 80">
  <path d="M10 70 V10 M10 70 H110" stroke="#222" fill="none"/>
  <path d="M10 60 Q40 0 60 40 T110 20" stroke="#c43" stroke-width="3" fill="none"/>
</svg>
'''
LISP = '''(defpackage :shapes (:use :cl))
(in-package :shapes)

(defun area (width height)
  (* width height))

(defun report (shape)
  (let ((unused 1))
    (area 2)))
'''
FILES = {"src/main.cpp": CPP, "src/mesh.h": MESH, "tools/steps.py": PY, "lisp/shapes.lisp": LISP,
         "compile_flags.txt": "-std=c++20\n", "src/shape.h": "#pragma once\n#include <string>\nnamespace demo {\nclass Shape {\n    std::string name_;\n    int broken = \"x\";\n};\n}\n", "README.md": "# Demo\n\nneedle one\n", "py/.python-version": "3.9\n", "py/m.py": "match 1:\n    case 1:\n        pass\n", "tex/main.tex": TEX.replace("\\bibliography{refs}", "\\input{plots}\n\\bibliography{refs}"), "tex/plots.tex": PLOTS, "tex/refs.bib": BIB, "notes/a.txt": "a needle here\nand a Needle there\n"}
M, P, L = "src/main.cpp", "tools/steps.py", "lisp/shapes.lisp"

TREE = "lisp notes py src src/main.cpp src/mesh.h src/shape.h tex tools compile_flags.txt README.md"  # once src is open

# name: (file to open, extra arguments, steps)
# Too long for the window: words, one without a place to break, tabs with wide characters
LONG = "short\n    " + " ".join(f"word{i:02}" for i in range(60)) + "\n" + "x" * 400 + "\n\t" + "\u6f22\u5b57 (a, b) " * 40 + "\nend\n"

S = {
    "typing": ("new.txt", [], [
        ["text", "hello wor(ld"], ["expect", "text", "hello wor(ld)"], ["key", "cmd+z"], ["key", "cmd+z"], ["expect", "text", ""], ["key", "shift+cmd+z"], ["key", "shift+cmd+z"], ["expect", "text", "hello wor(ld)"],
        ["key", "cmd+a"], ["text", "b\na\nb"], ["key", "cmd+up"], ["key", "cmd+d"], ["key", "cmd+d"], ["expect", "cursors", 2], ["text", "xy"], ["expect", "text", "xy\na\nxy"], ["key", "escape"], ["expect", "cursors", 1],
        ["key", "cmd+c"], ["key", "cmd+v"], ["expect", "text", "xy\na\nxy\nxy"], ["key", "shift+cmd+k"], ["key", "alt+up"], ["expect", "text", "xy\nxy\na"], ["key", "cmd+x"], ["expect", "text", "xy\na"],
        ["key", "cmd+s"], ["expect", "dirty", False], ["key", "ctrl+k"], ["key", "cmd+k"], ["key", "cmd+q"], ["until", "is not a shortcut", 1000]]),
    "palette": (M, [], [
        ["key", "cmd+p"], ["until", "steps.py", 5000], ["text", "stepy"], ["shot", "palette"], ["key", "enter"], ["expect", "file", "steps.py"], ["key", "ctrl+-"], ["expect", "file", "main.cpp"], ["key", "ctrl+shift+-"], ["expect", "file", "steps.py"],
        ["key", "cmd+p"], ["text", "main:4"], ["key", "enter"], ["expect", "line", 4], ["key", "cmd+shift+p"], ["text", "split ed"], ["shot", "commands"], ["key", "enter"], ["expect", "panes", 2], ["expect", "focus", "editor"],
        ["key", "cmd+w"], ["expect", "panes", 1], ["key", "ctrl+g"], ["text", "8"], ["key", "enter"], ["expect", "line", 8], ["key", "cmd+w"], ["key", "cmd+shift+t"], ["expect", "file", "main.cpp"], ["expect", "line", 8],
        ["key", "cmd+shift+o"], ["text", "tw"], ["key", "enter"], ["until", "\"line\": 4", 9000]]),
    "cpp": (M, [], [
        ["key", "ctrl+g"], ["text", "9"], ["key", "enter"], ["key", "cmd+enter"], ["text", "m."], ["until", "\"sides", 9000], ["text", "si"], ["wait", 300], ["shot", "suggest"], ["key", "tab"], ["text", ";"], ["until", "m.size();", 500], ["key", "cmd+enter"], ["text", "twi"], ["until", "\"twice(int", 9000], ["key", "tab"], ["text", "4);"], ["until", "    twice(4);", 500], ["key", "cmd+shift+k"], ["key", "up"], ["key", "end"],
        ["key", "cmd+enter"], ["text", "int bad = \"x\";"], ["until", "annot initialize", 9000], ["key", "f8"], ["wait", 250], ["shot", "problem"], ["expect", "line", 11], ["key", "escape"],
        ["key", "cmd+s"], ["until", "AA", 3000], ["key", "shift+cmd+k"], ["until", "\"problems\": []", 9000]]),
    "header": ("src/shape.h", [], [["until", "annot initialize", 9000], ["expect", "problems", ["6 clang: Cannot initialize a member subobject of type 'int' with an lvalue of type 'const char[2]'"]]]),
    "session": (M, [], [["key", "cmd+j"], ["wait", 200], ["key", "cmd+b"], ["wait", 200], ["key", "cmd+b"], ["key", "cmd+j"], ["expect", "focus", "editor"]]),
    # Commands of the user. What they do depends on the file, which is saved first.
    "slash": ("sub dir/it's.py", [], [
        ["text", "print('one-' + 'two', __import__('sys').argv[1:])"], ["key", "cmd+p"], ["text", "/"], ["until", "\"/format\",\n  \"/hold\",\n  \"/lint\",\n  \"/make\",\n  \"/run\",\n  \"/top\"", 1000], ["shot", "slash"],
        ["text", "run"], ["shot", "slash-run"], ["key", "enter"], ["until", "one-two []", 15000], ["expect", "dirty", False], ["expect", "focus", "editor"], ["expect", "terminals", "1 bottom 288"],
        ["idle", 20000], ["wait", 200], ["key", "cmd+shift+p"], ["text", "/run a 'b c'"], ["wait", 50], ["key", "enter"], ["until", "one-two ['a', 'b c']", 15000], ["expect", "terminals", "1 bottom 288"], ["shot", "slash-done"],
        ["idle", 20000], ["wait", 200], ["key", "cmd+p"], ["text", "/make"], ["key", "enter"], ["until", "\\nmade-its-1", 8000],
        ["open", "notes/a.txt"], ["idle", 20000], ["wait", 200], ["run", "/make"], ["until", "\\nmade-text-a.txt", 8000], ["run", "/run"], ["until", "/run is not set up for a.txt", 500], ["run", "/nope"], ["until", "no command /nope", 500],
        ["key", "cmd+down"], ["key", "cmd+p"], ["text", "/"], ["until", "\"/hold\",\n  \"/make\",\n  \"/top\",\n  \"/format\",\n  \"/lint\",\n  \"/run\"", 1000], ["key", "escape"], ["key", "cmd+shift+p"], ["text", "/top"], ["key", "enter"], ["expect", "line", 1],
        ["run", "/hold"], ["until", "holding", 9000], ["wait", 300], ["expect", "terminals", "1 bottom 288"], ["run", "/make"], ["until", "2 bottom 288", 500], ["until", "\\nmade-text-a.txt", 9000]]),
    # Flags from the settings are suggested, any other is passed on too
    "slashflags": (P, [], [
        ["key", "cmd+p"], ["text", "/ec"], ["wait", 50], ["key", "tab"], ["expect", "palette", ["/echo", "--fix", "--fast", "--only="]], ["shot", "slash-flags"], ["text", "--fa"], ["expect", "palette", ["/echo", "--fast"]], ["key", "tab"], ["expect", "palette", ["/echo", "--fix", "--only="]],
        ["text", "on"], ["key", "tab"], ["text", "E"], ["expect", "palette", ["/echo"]], ["text", " "], ["expect", "palette", ["/echo", "--fix"]], ["key", "down"], ["key", "enter"], ["expect", "palette", ["/echo"]], ["expect", "focus", "palette"], ["text", "--no-such-flag 'a b'"], ["shot", "slash-flags-2"], ["key", "enter"], ["until", "got ['--fast', '--only=E', '--fix', '--no-such-flag', 'a b']", 15000],
        ["key", "cmd+shift+p"], ["text", "/lint "], ["until", "\"/lint\",\n  \"--fix\"", 500], ["shot", "slash-flags-3"], ["key", "tab"], ["key", "tab"], ["expect", "focus", "palette"], ["key", "escape"],
        # What a command changes in the file shows up in the editor
        ["idle", 20000], ["wait", 200], ["run", "/echo --write"], ["until", "written = 1", 15000], ["expect", "dirty", False],
        ["idle", 20000], ["wait", 200], ["key", "cmd+a"], ["text", "a  =  1"], ["run", "/format"], ["until", "\"text\": \"a = 1\\n\"", 15000], ["expect", "dirty", False]]),
    # Zooming leaves the left edge of the text where it is
    "zoomleft": (M, [], [["move", 500, 300], ["wait", 100], ["same", "textLeft"], ["shot", "zoom-1"], ["pinch", 0.5], ["wait", 100], ["same", "textLeft"], ["shot", "zoom-2"], ["pinch", -0.5], ["wait", 100], ["same", "textLeft"], ["open", "nb/report.ipynb"], ["wait", 100], ["same", "textLeft", "nb"], ["pinch", 0.6], ["wait", 100], ["same", "textLeft", "nb"], ["shot", "zoom-3"]]),
    # The first answers are guesses, as from clangd while it reads the headers
    # Its first start on a computer can take clangd longer than Nib waits before it shows the guesses
    "slowerserver": (M, [], [["key", "ctrl+g"], ["text", "9"], ["key", "enter"], ["key", "cmd+enter"], ["text", "m."], ["until", "\"Mesh\"", 20000], ["until", "\"sides\"", 20000], ["key", "escape"], ["wait", 500], ["expect", "suggest", []]]),
    "slowserver": (M, [], [
        ["key", "ctrl+g"], ["text", "9"], ["key", "enter"], ["key", "cmd+enter"], ["text", "m."], ["until", "\"sides", 5000], ["key", "tab"], ["until", "m.sides", 500]]),
    "navigate": (M, [], [
        ["until", "\"status\": \"main", 5000], ["key", "ctrl+g"], ["text", "10:15"], ["key", "enter"], ["key", "f12"], ["until", "\"line\": 4", 9000], ["key", "ctrl+-"], ["expect", "line", 10],
        ["key", "cmd+k"], ["key", "cmd+i"], ["until", "int twice", 9000], ["wait", 200], ["shot", "hover"], ["key", "escape"], ["key", "shift+f12"], ["until", "\"prompt\": \"3 references", 4000] , ["key", "escape"],
        ["key", "f2"], ["text", "dbl"], ["key", "enter"], ["until", "dbl(21)", 9000], ["until", "3 changes in 1 file", 1000], ["key", "cmd+z"], ["until", "twice(21)", 1000]]),
    "notebookview": ("nb/report.ipynb", [], [
        ["expect", "mode", "cells"], ["expect", "cell", 1], ["wait", 900], ["shot", "notebook-1"], ["expect", "dirty", False], ["scroll", 0, 700], ["wait", 500], ["shot", "notebook-2"], ["scroll", 0, 700], ["wait", 400], ["shot", "notebook-3"],
        ["dark", 0], ["scroll", 0, -3000], ["wait", 200], ["shot", "notebook-4"], ["key", "enter"], ["expect", "mode", "text"], ["wait", 300], ["shot", "notebook-5"], ["key", "escape"], ["expect", "mode", "cells"], ["expect", "dirty", False]]),
    # A plot that is scrolled to long after the notebook was opened
    "notebooklater": ("nb/later.ipynb", [], [
        ["expect", "plots", 0], ["wait", 4000], ["expect", "plots", 0], ["scroll", 0, 9000], ["until", "\"plots\": 1", 3000], ["wait", 100], ["shot", "notebook-later"]]),
    # A plot on the screen is still there after a while in another app, and one that was left for long comes back
    "notebookaway": ("nb/later.ipynb", [], [
        ["scroll", 0, 9000], ["until", "\"plots\": 1", 3000], ["away", 40], ["expect", "plots", 1], ["away", 400], ["expect", "plots", 1],
        ["scroll", 0, -9000], ["wait", 1000], ["away", 400], ["wait", 300], ["expect", "plots", 0], ["scroll", 0, 9000], ["until", "\"plots\": 1", 3000]]),
    # Formulas are typeset, in the text and on their own; what LaTeX does not know stays as it is written
    # Videos in outputs play where the system has what it takes, and everything else goes to the browser
    "notebookfilm": ("nb/film.ipynb", [], [
        ["until", "\"videos\": \"paused 0.0 of 3.0, 160x120\"", 8000], ["wait", 200], ["shot", "film-1"], ["click", 300, 260], ["until", "\"videos\": \"playing 0.5", 4000], ["until", "playing 2.5", 4000], ["until", "playing 0.3", 4000],
        ["click", 300, 260], ["until", "\"videos\": \"paused", 1000], ["same", "videos"], ["wait", 300], ["same", "videos"], ["shot", "film-2"],
        # The slider, held and let go
        ["grab", 200, 388], ["over", 290, 388], ["wait", 400], ["shot", "film-green"], ["over", 365, 388], ["wait", 400], ["release", 365, 388], ["until", "\"videos\": \"paused 2.", 1000], ["shot", "film-blue"],
        ["click", 164, 388], ["until", "\"videos\": \"playing", 1000], ["until", "playing 0.3", 4000]]),
    # One that a cell has just made starts by itself, and waits while it is out of sight
    "notebookfilmrun": ("nb/small.ipynb", [], [
        ["key", "cmd+down"], ["key", "enter"], ["key", "cmd+a"], ["text", "import base64\nfilm = base64.b64encode(open('colours.mp4', 'rb').read()).decode()\n"],
        ["text", "display({'text/plain': '<HTML object>', 'text/html': '<video width=320 height=240 autoplay loop><source src=\"data:video/mp4;base64,' + film + '\"></video>'"], ["key", "delete"], ["text", "})"], ["key", "ctrl+enter"],
        ["until", "\"videos\": \"playing 0.5", 25000], ["until", "playing 0.1", 4000]]),
    "notebookfilmfile": ("nb/filmfile.ipynb", [], [
        ["until", "paused 0.0 of 3.0, 160x120", 8000], ["until", "failed", 8000], ["wait", 200], ["shot", "film-file"]]),
    "notebookpage": ("nb/page.ipynb", [], [
        ["wait", 300], ["shot", "page-1"], ["expect", "browsed", ""], ["run", "notebook.cellOutput.openInBrowser"], ["until", "<script>draw(", 1000], ["until", "<title>page.ipynb</title><base href=", 1000],
        ["run", "notebook.cellOutput.copy"], ["expect", "clip", "Loading\u2026"], ["click", 205, 357], ["until", "https://example.com/film.mp4", 1000], ["expect", "videos", ""]]),
    "notebookmaths": ("nb/maths.ipynb", [], [
        ["until", "\"formulas\": \"9 shown, 1 failed, 0 busy", 20000], ["wait", 200], ["shot", "maths-1"], ["key", "down"], ["key", "enter"], ["wait", 100], ["shot", "maths-2"],
        ["key", "cmd+up"], ["key", "down"]] + [["key", "right"]] * 15 + [["key", "cmd+k"], ["key", "cmd+i"], ["until", "\"preview\": \"shown", 15000], ["wait", 100], ["shot", "maths-3"], ["key", "escape"], ["key", "escape"], ["expect", "dirty", False],
        ["dark", 0], ["key", "cmd+="], ["key", "cmd+="], ["wait", 300], ["shot", "maths-4"], ["scroll", 0, 900], ["wait", 200], ["shot", "maths-5"]]),
    "notebookmathsmd": ("nb/maths.md", [], [
        ["key", "ctrl+g"], ["text", "4:16"], ["key", "enter"], ["key", "cmd+k"], ["key", "cmd+i"], ["until", "\"preview\": \"shown", 15000], ["wait", 100], ["shot", "maths-md-1"], ["key", "escape"],
        ["key", "ctrl+g"], ["text", "7:3"], ["key", "enter"], ["key", "cmd+k"], ["key", "cmd+i"], ["until", "\"preview\": \"shown", 15000], ["wait", 100], ["shot", "maths-md-2"], ["key", "escape"],
        ["key", "ctrl+g"], ["text", "17:3"], ["key", "enter"], ["key", "cmd+k"], ["key", "cmd+i"], ["until", "\"preview\": \"shown", 15000], ["wait", 100], ["shot", "maths-md-3"]]),
    "notebookrun": ("nb/small.ipynb", [], [
        ["expect", "kernel", "off"], ["expect", "cells", ["m # Title\ntext", "c7 x = 20\nprint('hi')", "c x + 1", "c import json\nundefined_name\nx"]], ["key", "shift+enter"], ["expect", "cell", 2], ["expect", "kernel", "off"],
        ["key", "shift+enter"], ["until", "=> hi", 20000], ["expect", "cell", 3], ["key", "ctrl+enter"], ["until", "x + 1 => 21", 5000], ["expect", "kernel", "idle"], ["expect", "dirty", True], ["key", "shift+enter"], ["key", "shift+enter"], ["until", "=> NameError: name 'undefined_name' is not defined", 5000], ["wait", 200], ["shot", "notebook-run"],
        # A failing cell stops the ones after it
        ["expect", "cell", 5], ["expect", "mode", "text"], ["text", "import time\nfor i in range(400):\n"], ["text", "time.sleep(0.05)"], ["key", "ctrl+enter"], ["until", "\"kernel\": \"busy\"", 3000], ["wait", 200], ["shot", "notebook-busy"], ["key", "escape"], ["key", "i"], ["key", "i"], ["until", "KeyboardInterrupt", 5000], ["until", "\"kernel\": \"idle\"", 2000],
        ["key", "b"], ["text", "name = input('Who?')\nprint('Hello', name)"], ["key", "alt+enter"], ["until", "\"prompt\": \"Who?\"", 5000], ["text", "Ada"], ["key", "enter"], ["until", "=> Hello Ada", 5000], ["text", "die()"], ["key", "ctrl+enter"], ["until", "The kernel has stopped", 9000], ["expect", "kernel", "off"],
        ["key", "cmd+s"], ["until", "\"dirty\": false", 1000]]),
    "notebookedit": ("nb/small.ipynb", [], [
        ["text", "zz"], ["expect", "dirty", False], ["key", "down"], ["expect", "cell", 2], ["key", "j"], ["expect", "cell", 3], ["key", "k"], ["key", "up"], ["expect", "cell", 1], ["key", "b"], ["expect", "mode", "text"], ["text", "y = 1"], ["expect", "cells", ["m # Title\ntext", "c y = 1", "c7 x = 20\nprint('hi')", "c x + 1", "c import json\nundefined_name\nx"]],
        ["key", "cmd+a"], ["text", "z = 2"], ["key", "escape"], ["key", "alt+down"], ["expect", "cell", 3], ["key", "m"], ["key", "d"], ["key", "d"], ["expect", "cells", ["m # Title\ntext", "c7 x = 20\nprint('hi')", "c x + 1", "c import json\nundefined_name\nx"]],
        ["key", "z"], ["until", "m z = 2", 500], ["key", "shift+z"], ["key", "cmd+up"], ["key", "c"], ["key", "down"], ["key", "v"], ["expect", "cell", 3], ["until", "print('hi')\",\n  \"m # Title", 500], ["key", "x"], ["key", "cmd+up"], ["key", "enter"], ["key", "cmd+down"], ["key", "enter"], ["text", "more"], ["key", "escape"], ["wait", 300],
        ["expect", "cells", ["m # Title\ntext\nmore", "c7 x = 20\nprint('hi')", "c x + 1", "c import json\nundefined_name\nx"]], ["until", "undefined_name", 1], ["key", "cmd+down"], ["until", "is not defined", 25000], ["wait", 300], ["shot", "notebook-edit"],
        # Search and go to line reach the text of cells
        ["key", "cmd+f"], ["text", "undefined"], ["expect", "find", 1], ["key", "enter"], ["key", "escape"], ["expect", "cell", 4], ["expect", "mode", "text"], ["key", "cmd+s"], ["expect", "dirty", False], ["key", "cmd+shift+f"], ["text", "print('hi')"], ["until", "\"hits\": 1", 5000], ["key", "enter"], ["expect", "cell", 2], ["expect", "mode", "text"]]),
    # Commands of IPython are no mistakes
    "notebookmagic": ("nb/small.ipynb", [], [
        ["key", "cmd+down"], ["key", "enter"], ["key", "cmd+a"], ["text", "%time x\n!ls\nbad_name\nx"], ["until", "bad_name\\\" is not defined", 25000], ["until", "Undefined name `bad_name`", 9000], ["wait", 600], ["until", "\"problems\": [\n  \"12 ", 3000], ["shot", "notebook-magic"]]),
    "notebookgit": ("nb/small.ipynb", [], [
        ["until", "\"status\": \"main", 5000], ["key", "cmd+down"], ["key", "enter"], ["text", "def f(a,b): return (a+b)\n"], ["key", "shift+alt+f"], ["until", "def f(a, b):\\n    return a + b", 9000], ["until", "c7 x = 20\\nprint(\\\"hi\\\")", 100], ["wait", 200], ["shot", "notebook-format"],
        ["key", "cmd+s"], ["until", "\"dirty\": false", 2000], ["key", "ctrl+shift+g"], ["wait", 900], ["shot", "notebook-scm"], ["key", "ctrl+shift+g"], ["key", "cmd+1"], ["key", "cmd+z"], ["until", "import json\\nundefined_name\\nx\"", 500]]),
    "notebookmouse": ("nb/small.ipynb", [], [
        # Run by the button, edit with a click, add with a button, then drag over the text
        ["wait", 300], ["click", 225, 415], ["expect", "cell", 5], ["expect", "mode", "text"], ["text", "added"], ["wait", 100], ["click", 200, 132], ["expect", "cell", 1], ["expect", "mode", "cells"], ["wait", 100], ["click", 118, 201], ["until", "=> hi", 20000], ["expect", "cell", 2],
        ["wait", 100], ["drag", 151, 222, 189, 222], ["expect", "mode", "text"], ["wait", 100], ["text", "p"], ["key", "escape"], ["until", "x = 20\\np('hi')", 500], ["click", 200, 132, "", 2], ["expect", "mode", "text"], ["expect", "cell", 1], ["wait", 100], ["shot", "notebook-mouse"]]),
    # Text in outputs and formatted cells can be selected and copied, and the buttons above the cells work
    "notebookcopy": ("nb/small.ipynb", [], [
        ["wait", 300], ["shot", "notebook-bar"], ["click", 170, 55], ["until", "=> NameError", 20000], ["until", "x + 1 => 21", 100], ["until", "\"kernel\": \"idle\"", 3000], ["wait", 200],
        ["drag", 151, 258, 400, 258], ["expect", "selected", "hi"], ["expect", "cell", 2], ["expect", "mode", "cells"], ["key", "cmd+c"], ["expect", "clip", "hi"], ["wait", 100], ["shot", "notebook-copy"],
        ["key", "down"], ["expect", "selected", ""], ["key", "cmd+c"], ["expect", "clip", "x + 1"],
        ["drag", 151, 105, 600, 147], ["expect", "selected", "Title\ntext"], ["key", "cmd+c"], ["expect", "clip", "Title\ntext"], ["click", 160, 147, "", 2], ["expect", "mode", "text"], ["expect", "selected", ""], ["key", "escape"], ["wait", 200],
        ["choose", "Copy Output"], ["click", 200, 258, "right"], ["until", "\"clip\": \"hi", 1000], ["wait", 100], ["click", 151, 258, "", 2], ["expect", "selected", "hi"], ["clip", "-"], ["choose", "Copy"], ["click", 160, 258, "right"], ["until", "\"clip\": \"hi\"", 1000],
        # Hide and show, headings and clearing
        ["key", "3"], ["until", "m1 ### x = 20\\nprint", 500], ["key", "1"], ["until", "m1 # x = 20\\nprint", 500], ["key", "z"], ["key", "z"], ["until", "c1 x = 20", 500],
        ["run", "notebook.clearAllCellsOutputs"], ["expect", "cells", ["m # Title\ntext", "c x = 20\nprint('hi')", "c x + 1", "c import json\nundefined_name\nx"]], ["run", "jupyter.restartkernelandrunuptoselectedcell"], ["until", "=> hi", 20000], ["until", "\"kernel\": \"idle\"", 3000], ["wait", 200], ["until", "\"c x + 1\"", 100]]),
    # A long output copies whole, although its middle is left out of the picture
    "notebooklong": ("nb/report.ipynb", [], [
        ["key", "cmd+down"], ["key", "up"], ["key", "up"], ["key", "up"], ["key", "up"], ["wait", 600], ["expect", "cell", 3], ["shot", "notebook-long"], ["grab", 136, 170], ["over", 700, 660], ["wait", 50], ["over", 700, 660], ["until", "line 24\\nline 25\\nline 26", 100], ["until", "line 49\\nline 50", 100], ["release", 700, 660], ["shot", "notebook-long-2"],
        ["click", 150, 190, "", 3], ["until", "\"selected\": \"line ", 100], ["key", "cmd+c"], ["until", "\"clip\": \"line ", 100]]),
    "python": (P, [], [
        ["until", "not assignable", 25000], ["until", "imported but unused", 9000], ["key", "cmd+shift+m"], ["wait", 500], ["shot", "python"], ["key", "enter"], ["expect", "line", 1], ["key", "escape"], ["key", "escape"],
        ["key", "cmd+down"], ["text", "os.path.ex"], ["until", "\"exists\"", 15000], ["key", "enter"], ["until", "os.path.exists", 1000]]),
    # Code in an f-string is completed like any other
    "fstring": (P, [], [
        ["until", "not assignable", 25000], ["key", "cmd+down"], ["text", "label = f'"], ["text", "{"], ["until", "label = f'{}'", 500], ["text", "os.path.ex"], ["until", "\"exists\"", 15000], ["key", "enter"], ["until", "f'{os.path.exists}'", 1000],
        ["key", "end"], ["text", "\nwide = f\"\"\"\n{total([]):>{len(label)}.2f} {label!r} {{no}} {'yes' if count else 3} text"], ["wait", 400], ["shot", "fstring"]]),
    # `match` needs 3.10. The project says 3.9 first, then 3.12 while the file is open.
    "pyversion": ("py/m.py", [], [["expect", "python", "3.9"], ["until", "require Python 3.10", 15000], ["until", "on Python 3.9", 5000],
        ["write", "py/.python-version", "3.12\n"], ["until", "\"python\": \"3.12\"", 5000], ["until", "\"problems\": []", 15000], ["wait", 200], ["shot", "pyversion"]]),
    "lisp": (L, [], [
        ["until", "never used", 9000], ["until", "called with one argument", 100], ["key", "ctrl+g"], ["text", "9"], ["key", "enter"], ["wait", 400], ["shot", "lisp"],
        ["key", "ctrl+g"], ["text", "9:6"], ["key", "enter"], ["key", "f12"], ["expect", "line", 4], ["key", "cmd+down"], ["text", "(defun ok ()\n1"], ["until", "(defun ok ()\\n  1)", 500], ["key", "cmd+down"], ["text", "\n(foo"], ["key", "delete"], ["until", "never closed", 9000]]),
    # The tree shows lisp, notes, py, src, tex, tools as rows 1 to 6 of 26 points each, from y = 78.
    "filemenu": (M, [], [
        ["key", "cmd+b"], ["wait", 400], ["choose", "New Folder\u2026"], ["click", 100, 117, "right"], ["until", "New folder in notes", 1000], ["text", "deep"], ["key", "enter"], ["until", "notes/deep\"", 1000],
        ["choose", "Duplicate"], ["click", 100, 169, "right"], ["until", "notes/a copy.txt", 1000], ["shot", "whitespace-tree"], ["click", 100, 169, "right"], ["until", "notes/a copy 2.txt", 1000],
        ["choose", "Rename\u2026"], ["click", 100, 143, "right"], ["until", "Rename deep", 1000], ["text", "low"], ["key", "enter"], ["until", "notes/low\"", 1000],
        ["choose", "Copy Relative Path"], ["click", 100, 117, "right"], ["until", "\"clip\": \"notes\"", 1000],
        ["choose", "New File\u2026"], ["click", 100, 143, "right"], ["until", "New file, rel", 1000], ["text", "x.txt"], ["key", "enter"], ["until", "\"file\": \"x.txt\"", 1000], ["wait", 200], ["shot", "filemenu"],
        ["choose", "Nothing"], ["click", 100, 117, "right"], ["wait", 100], ["expect", "file", "x.txt"], ["click", 600, 300, "right"], ["expect", "file", "x.txt"]]),
    # Rows are 26 points high, the first one, lisp, is at y = 91. Later ones move as folders open.
    "filedrag": (M, [], [
        ["key", "cmd+b"], ["wait", 400], ["click", 100, 169], ["wait", 200], ["expect", "tree", TREE.split()],
        # Asks first; the answer is no, then yes
        ["drag", 100, 221, 100, 299], ["wait", 100], ["expect", "tree", TREE.split()], ["answer", 0],
        ["grab", 100, 221], ["over", 100, 240], ["expect", "dropInto", ""], ["over", 100, 299], ["wait", 100], ["expect", "dropInto", "tools"], ["shot", "file-drag"], ["release", 100, 299], ["until", "\"tools/mesh.h\"", 1000],
        ["expect", "tree", "lisp notes py src src/main.cpp src/shape.h tex tools tools/mesh.h tools/steps.py compile_flags.txt README.md".split()], ["expect", "treeSel", "tools/mesh.h"], ["expect", "focus", "tree"],
        # An open file with unsaved edits goes along, here to the top
        ["click", 600, 300], ["key", "cmd+up"], ["text", "// x"], ["drag", 100, 195, 100, 600], ["until", "\"treeSel\": \"main.cpp\"", 1000], ["expect", "dirty", True], ["key", "cmd+s"], ["expect", "dirty", False],
        ["expect", "tree", "lisp notes py src src/shape.h tex tools tools/mesh.h tools/steps.py compile_flags.txt main.cpp README.md".split()],
        # With Option it is a copy. Replacing asks, and here the answer is no
        ["drag", 100, 377, 100, 117, "alt"], ["until", "\"notes/README.md\"", 1000], ["expect", "treeSel", "notes/README.md"], ["answer", 1], ["drag", 100, 429, 100, 117], ["wait", 100],
        ["expect", "tree", "lisp notes notes/a.txt notes/README.md py src src/shape.h tex tools tools/mesh.h tools/steps.py compile_flags.txt main.cpp README.md".split()],
        # Never into itself, and folders do not open in panes
        ["answer", 0], ["grab", 100, 117], ["over", 100, 130], ["over", 100, 143], ["wait", 50], ["expect", "dropInto", ""], ["release", 100, 143], ["drag", 100, 117, 900, 400], ["wait", 100], ["expect", "grid", "*main.cpp"],
        # A closed folder opens when the mouse waits on it; Escape leaves everything as it is
        ["grab", 100, 143], ["over", 100, 120], ["over", 100, 91], ["until", "lisp/shapes.lisp", 3000], ["key", "escape"], ["release", 100, 91], ["wait", 100], ["until", "\"notes/a.txt\"", 100],
        # A whole folder, and a file from another program
        ["drag", 100, 143, 100, 221], ["until", "\"py/notes/a.txt\"", 1000], ["files", "tools/steps.py", 100, 91], ["until", "\"lisp/steps.py\"", 1000], ["answer", 1], ["files", "tex", 100, 91], ["wait", 100], ["answer", 0], ["files", "tools", 100, 91], ["until", "\"lisp/tools\"", 1000], ["until", "\"tools/steps.py\"", 100], ["wait", 200], ["shot", "file-dragged"]]),
    # Several at once, with Command, Shift and the arrows
    "filepick": (M, [], [
        ["key", "cmd+b"], ["wait", 400], ["click", 100, 169], ["wait", 200], ["click", 100, 195], ["click", 100, 247, "cmd"], ["click", 100, 351, "cmd"], ["expect", "treePicks", "README.md, src/main.cpp, src/shape.h"], ["click", 100, 351, "cmd"], ["expect", "treePicks", "src/main.cpp, src/shape.h"],
        # Asked once for all of them
        ["drag", 100, 247, 100, 299], ["wait", 100], ["expect", "tree", TREE.split()], ["answer", 0], ["grab", 100, 247], ["over", 100, 260], ["over", 100, 299], ["wait", 100], ["expect", "dropInto", "tools"], ["shot", "file-pick"], ["release", 100, 299], ["until", "\"tools/shape.h\"", 1000],
        ["expect", "tree", "lisp notes py src src/mesh.h tex tools tools/main.cpp tools/shape.h tools/steps.py compile_flags.txt README.md".split()], ["expect", "treePicks", "tools/main.cpp, tools/shape.h"], ["expect", "file", "main.cpp"],
        # A range, copied into a folder. Escape lets go of it
        ["click", 100, 351], ["expect", "treePicks", ""], ["click", 100, 299, "shift"], ["expect", "treePicks", "compile_flags.txt, tools/shape.h, tools/steps.py"], ["click", 100, 195, "cmd"], ["move", 600, 300], ["wait", 100], ["shot", "file-blocks"], ["click", 100, 195, "cmd"], ["key", "cmd+c"], ["click", 100, 91], ["key", "cmd+v"], ["until", "\"lisp/steps.py\"", 1000],
        ["expect", "treePicks", "lisp/compile_flags.txt, lisp/shape.h, lisp/steps.py"], ["key", "escape"], ["expect", "treePicks", ""], ["expect", "focus", "tree"],
        ["click", 100, 91], ["key", "shift+down"], ["key", "shift+down"], ["expect", "treePicks", "lisp, notes, py"], ["key", "shift+up"], ["expect", "treePicks", "lisp, notes"], ["key", "down"], ["expect", "treePicks", ""], ["expect", "treeSel", "py"],
        # What lies in a chosen folder goes with it, and is not counted again
        ["key", "cmd+a"], ["key", "shift+alt+cmd+c"], ["expect", "clip", "lisp\nnotes\npy\nsrc\ntex\ntools\ncompile_flags.txt\nREADME.md"], ["answer", 1], ["key", "cmd+backspace"], ["wait", 100], ["until", "\"README.md\"", 100],
        # Files, but not folders, open in a pane
        ["key", "escape"], ["click", 100, 143, "cmd"], ["click", 100, 325, "cmd"], ["click", 100, 377, "cmd"], ["expect", "treePicks", "README.md, py, tools/steps.py"], ["drag", 100, 377, 800, 400], ["until", "steps.py,*README.md", 1000],
        ["choose", "Open in Default Program"], ["click", 100, 351, "right"], ["until", "demo/compile_flags.txt\"", 500], ["run", "openInDefaultProgram"], ["until", "demo/compile_flags.txt\"", 500], ["click", 600, 300], ["run", "openInDefaultProgram"], ["until", "demo/README.md\"", 500]]),
    # The plugins that come with Nib
    "plugins": ("notes/todo.py", [], [
        ["until", "\"marks\": \"1 TODO, 4 FIXME\"", 3000], ["expect", "indent", "3 spaces"], ["shot", "plugins"],
        ["key", "enter"], ["until", "\"marks\": \"2 TODO, 5 FIXME\"", 2000], ["key", "cmd+z"], ["until", "\"marks\": \"1 TODO, 4 FIXME\"", 2000],
        ["run", "todo.list"], ["until", "TODO first", 2000], ["text", "FIXME"], ["key", "enter"], ["until", "\"line\": 4", 2000], ["expect", "focus", "editor"],
        # Bookmarks move with the text, and are there again after the file was closed
        ["key", "alt+cmd+k"], ["until", "4 flag", 2000], ["key", "cmd+home"], ["key", "alt+cmd+k"], ["until", "1 flag", 2000], ["key", "alt+cmd+l"], ["until", "\"line\": 4", 2000], ["key", "alt+cmd+l"], ["until", "\"line\": 1", 2000],
        ["key", "cmd+enter"], ["key", "shift+cmd+k"], ["key", "cmd+home"], ["key", "shift+cmd+enter"], ["until", "2 flag", 2000], ["until", "5 flag", 2000], ["shot", "bookmarks"], ["key", "cmd+s"], ["wait", 200], ["key", "cmd+w"], ["wait", 200],
        ["run", "bookmarks.list"], ["until", "FIXME second", 2000], ["key", "down"], ["key", "enter"], ["until", "\"file\": \"todo.py\"", 2000], ["until", "5 flag", 2000],
        ["run", "bookmarks.clear"], ["until", "\"marks\": \"2 TODO, 5 FIXME\"", 2000],
        # Saving follows .editorconfig, and a plugin can be turned off
        ["key", "cmd+end"], ["text", "x = 1  "], ["key", "cmd+s"], ["until", "x = 1\\n\"", 2000],
        ["run", "plugins.manage"], ["until", "Notes in Comments", 1000], ["text", "Notes in"], ["key", "enter"], ["until", "\"marks\": \"\"", 2000], ["run", "todo.list"], ["until", "is turned off", 1000],
        ["run", "plugins.manage"], ["text", "EditorConfig"], ["key", "enter"], ["until", "\"indent\": \"4 spaces\"", 2000]]),
    # A plugin from others, which is off until somebody agrees to what it may do
    "guests": (M, [], [
        ["run", "guest.read"], ["until", "Unknown command", 1000],
        ["run", "plugins.manage"], ["until", "\"wrong\"", 1000], ["shot", "plugins-list"], ["text", "Tester"], ["answer", 1], ["key", "enter"], ["wait", 200], ["run", "guest.change"], ["until", "Unknown command: guest.change", 1000],
        ["run", "plugins.manage"], ["text", "Tester"], ["answer", 0], ["key", "enter"], ["wait", 200], ["key", "alt+cmd+g"], ["until", "Tester: Which", 8000], ["shot", "guest-pick"], ["text", "two"], ["key", "enter"], ["until", "pick=7 item=1", 2000],
        ["expect", "focus", "editor"], ["text", "x"], ["until", "change=0 new=1 was=1", 2000], ["key", "cmd+z"],
        ["run", "guest.trap"], ["until", "Tester was stopped: it gave up", 2000], ["shot", "guest-stopped"], ["text", "y"], ["key", "cmd+z"],
        ["run", "plugins.reload"], ["wait", 200], ["run", "guest.read"], ["until", "Tester: Which", 8000], ["key", "escape"],
        ["run", "plugins.manage"], ["text", "Tester"], ["key", "enter"], ["wait", 200], ["run", "guest.read"], ["until", "Unknown command", 1000]]),
    # Enter renames here, because keybindings.json says so
    "filekeys": (M, [], [
        ["key", "cmd+b"], ["wait", 400], ["click", 100, 117], ["click", 100, 143], ["expect", "file", "a.txt"], ["expect", "focus", "tree"], ["key", "f2"], ["expect", "focus", "palette"], ["text", "b"], ["key", "enter"], ["until", "\"notes/b.txt\"", 1000], ["expect", "focus", "tree"], ["expect", "treeSel", "notes/b.txt"], ["expect", "file", "b.txt"],
        ["key", "cmd+c"], ["key", "cmd+v"], ["until", "\"notes/b copy.txt\"", 1000], ["expect", "treeSel", "notes/b copy.txt"], ["key", "cmd+v"], ["until", "\"notes/b copy 2.txt\"", 1000],
        ["key", "cmd+x"], ["wait", 100], ["shot", "file-cut"], ["key", "down"], ["key", "down"], ["key", "down"], ["expect", "treeSel", "py"], ["key", "cmd+v"], ["until", "\"py/b copy 2.txt\"", 1000], ["key", "cmd+v"], ["until", "Copy or cut a file", 500],
        ["key", "alt+cmd+c"], ["until", "demo/py/b copy 2.txt", 500], ["key", "shift+alt+cmd+c"], ["expect", "clip", "py/b copy 2.txt"], ["key", "cmd+down"], ["expect", "file", "b copy 2.txt"], ["expect", "focus", "editor"],
        ["run", "workbench.view.explorer"], ["expect", "treeSel", "py/b copy 2.txt"], ["key", "enter"], ["until", "Rename b copy 2.txt", 500], ["key", "escape"], ["run", "workbench.view.explorer"], ["key", "cmd+backspace"], ["wait", 100], ["until", "\"py/b copy 2.txt\"", 100],
        # A second click goes on to the text
        ["click", 100, 91], ["wait", 100], ["click", 100, 117], ["expect", "focus", "tree"], ["click", 100, 117, "", 2], ["expect", "focus", "editor"], ["expect", "file", "shapes.lisp"]]),
    "latex": ("tex/main.tex", [], [
        ["until", "quotes", 100], ["until", "Use either", 9000], ["key", "ctrl+g"], ["text", "10"], ["key", "enter"], ["text", "\\subs"], ["until", "\"subsection", 9000], ["wait", 200], ["shot", "latex"], ["key", "tab"], ["until", "\\\\subsection", 500], ["expect", "line", 10],
        ["key", "cmd+a"], ["key", "right"], ["key", "ctrl+g"], ["text", "11"], ["key", "enter"], ["text", "\\ref{sec:"], ["until", "\"sec:intro", 9000], ["key", "tab"], ["until", "\\\\ref{sec:intro}", 500], ["key", "end"], ["text", " \\cite{kn"], ["until", "\"knuth", 9000], ["key", "tab"], ["until", "\\\\cite{knuth}", 500],
        ["key", "f12"], ["until", "\"file\": \"refs.bib\"", 9000], ["until", "already used", 3000], ["wait", 200], ["shot", "bibtex"]]),
    "texpreview": ("tex/plots.tex", [], [
        ["key", "ctrl+g"], ["text", "2:4"], ["key", "enter"], ["key", "cmd+k"], ["key", "cmd+i"], ["until", "\"preview\": \"shown", 15000], ["wait", 100], ["shot", "tex-math"], ["key", "escape"],
        ["key", "ctrl+g"], ["text", "8:6"], ["key", "enter"], ["key", "cmd+k"], ["key", "cmd+i"], ["until", "\"preview\": \"shown", 15000], ["wait", 100], ["shot", "tex-plot"], ["key", "escape"],
        ["key", "ctrl+g"], ["text", "12:12"], ["key", "enter"], ["key", "cmd+k"], ["key", "cmd+i"], ["until", "Undefined control sequence", 15000], ["wait", 100], ["shot", "tex-error"], ["key", "escape"],
        ["key", "ctrl+g"], ["text", "13:4"], ["key", "enter"], ["key", "cmd+k"], ["key", "cmd+i"], ["until", "Cannot find the image nope", 1000], ["key", "escape"],
        ["key", "cmd+down"], ["text", "\\includegraphics{" + os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "docs/theme-soot.png")], ["key", "cmd+k"], ["key", "cmd+i"], ["until", "\"preview\": \"shown", 3000], ["wait", 100], ["shot", "tex-image"], ["key", "escape"],
        ["move", 280, 114], ["wait", 50], ["move", 270, 114], ["until", "\"preview\": \"shown", 15000], ["move", 285, 92], ["wait", 50], ["until", "\"preview\": \"shown", 100], ["move", 900, 600], ["until", "\"preview\": \"\"", 1000],
        ["dark", 0], ["key", "ctrl+g"], ["text", "2:4"], ["key", "enter"], ["key", "cmd+k"], ["key", "cmd+i"], ["until", "\"preview\": \"shown", 15000], ["wait", 100], ["shot", "tex-light"]]),
    "texpairs": ("tex/plots.tex", [], [
        ["key", "cmd+down"], ["text", "\\begin{enu"], ["until", "\"enumerate", 9000], ["key", "tab"], ["until", "begin{enumerate}\\n\\\\end{enumerate}", 1000], ["key", "enter"], ["text", "one"], ["key", "enter"], ["text", "two"], ["until", "item one\\n  \\\\item two\\n\\\\end", 1000]]),
    # Rows are 21 points high and start at y = 40.
    "git": (M, [], [
        ["until", "Ada Lovelace", 5000], ["key", "ctrl+g"], ["text", "4"], ["key", "enter"], ["until", "\"note\": \"Grace Hopper, just now", 1000], ["until", "Double from the left", 100],
        ["move", 900, 60], ["wait", 50], ["move", 905, 64], ["until", "|init\"", 3000], ["wait", 250], ["shot", "git-blank"], ["move", 500, 600], ["wait", 40], ["move", 905, 114], ["until", "|Double from the left\\n\\nReads better", 3000], ["wait", 250], ["shot", "git-hover"],
        ["click", 1016, 234], ["until", "History of main.cpp", 3000], ["key", "escape"], ["expect", "card", ""], ["click", 160, 197], ["until", "Not committed yet. Before:|int main() {", 1000], ["key", "escape"], ["expect", "card", ""], ["expect", "line", 4], ["key", "cmd+k"], ["key", "cmd+g"], ["until", "\"view\": \"TMMMMMMF", 3000], ["wait", 300], ["shot", "git-commit"], ["expect", "tabs", 2],
        ["text", "x"], ["until", "only shows changes", 500], ["expect", "tabs", 2], ["key", "cmd+x"], ["key", "backspace"], ["expect", "dirty", False], ["key", "cmd+s"], ["key", "enter"], ["expect", "file", "main.cpp"],
        ["key", "cmd+k"], ["key", "cmd+d"], ["until", "main.cpp (changes)", 3000], ["until", "\"view\": \"F ", 100], ["wait", 300], ["shot", "git-diff"], ["key", "alt+f5"], ["key", "ctrl+tab"], ["wait", 200],
        ["key", "cmd+w"], ["wait", 100], ["key", "cmd+k"], ["key", "cmd+h"], ["until", "History of main.cpp", 3000], ["expect", "palette", ["Double from the left", "init"]], ["wait", 200], ["shot", "git-history"], ["key", "down"], ["key", "enter"], ["until", "\"view\": \"TMMMMF", 3000], ["key", "cmd+w"],
        ["run", "git.changedFiles"], ["until", "Changes since the last commit", 3000], ["expect", "palette", ["All changes", "README.md", "main.cpp"]], ["wait", 200], ["shot", "git-files"], ["text", "readme"], ["key", "enter"], ["until", "README.md (changes)", 3000], ["until", "\"view\": \"F---", 100], ["key", "enter"], ["until", "no longer exists", 500], ["key", "cmd+w"],
        ["run", "git.changedFiles"], ["until", "Changes since the last commit", 3000], ["key", "enter"], ["until", "All changes", 3000], ["wait", 200], ["shot", "git-all"]]),
    "gitscm": (M, [], [
        ["key", "ctrl+shift+g"], ["expect", "focus", "sidetext"], ["expect", "sidebar", "git"], ["until", "\"panel\": \"Changes: D README.md, M src/main.cpp\"", 5000], ["wait", 400], ["shot", "scm"],
        ["key", "cmd+enter"], ["until", "Write a message", 500], ["key", "down"], ["expect", "focus", "side"], ["key", "down"], ["key", "down"], ["key", "space"], ["until", "\"panel\": \"Staged Changes: M src/main.cpp | Changes: D README.md\"", 4000],
        ["write", M, "// both\n"], ["until", "Staged Changes: M src/main.cpp | Changes: D README.md, M src/main.cpp\"", 6000], ["move", 120, 193], ["wait", 200], ["shot", "scm-staged"],
        ["click", 60, 193], ["until", "main.cpp (staged)", 3000], ["wait", 200], ["shot", "scm-staged-page"], ["expect", "tabs", 2],
        ["click", 60, 271], ["until", "main.cpp (not staged)", 3000], ["wait", 200], ["expect", "tabs", 3], ["shot", "scm-open-page"],
        ["answer", 1], ["key", "cmd+w"], ["key", "cmd+w"], ["click", 60, 271], ["until", "main.cpp (not staged)", 3000], ["key", "ctrl+shift+g"], ["key", "tab"], ["key", "cmd+backspace"], ["wait", 300], ["until", "| Changes: D README.md, M src/main.cpp\"", 100],
        ["answer", 0], ["key", "cmd+backspace"], ["until", "| Changes: D README.md\"", 4000], ["until", "No changes since", 3000], ["key", "cmd+w"], ["until", "Mesh other", 3000],
        ["run", "git.unstageAll"], ["until", "\"panel\": \"Changes: D README.md, M src/main.cpp\"", 4000], ["run", "git.stage"], ["until", "Staged Changes: M src/main.cpp |", 4000],
        ["click", 60, 94], ["text", "Use a second mesh"], ["shot", "scm-message"], ["key", "cmd+enter"], ["until", "\"panel\": \"Changes: D README.md\"", 5000], ["until", "Push \u21911", 4000], ["until", "\"message\": \"\"", 5000], ["wait", 200], ["shot", "scm-push"],
        ["click", 100, 170], ["until", "\"buttons\": \"Commit All (1 File)\"", 6000],
        ["write", "new.txt", "n\n"], ["until", "D README.md, U new.txt", 6000], ["choose", "Discard Changes\u2026"], ["click", 60, 193, "right"], ["until", "\"panel\": \"Changes: U new.txt\"", 4000],
        ["key", "ctrl+shift+g"], ["expect", "focus", "editor"], ["key", "ctrl+shift+g"], ["expect", "focus", "sidetext"], ["text", "Add a note"], ["click", 100, 130], ["until", "\"panel\": \"No changes:\"", 5000], ["until", "Push \u21911", 4000],
        ["run", "workbench.view.explorer"], ["expect", "sidebar", "files"], ["run", "gitlens.showQuickRepoHistory"], ["until", "Use a second mesh", 3000]]),
    "picture": ("pics/ring.png", [], [
        ["until", "600 \u00d7 400  PNG", 4000], ["expect", "pictureZoom", 100], ["wait", 200], ["shot", "picture-png"], ["text", "abc"], ["clip", "x"], ["run", "editor.action.clipboardPasteAction"], ["run", "lineBreakInsert"], ["run", "editor.action.commentLine"], ["key", "cmd+s"], ["expect", "dirty", False], ["expect", "text", ""],
        ["key", "cmd+="], ["wait", 100], ["expect", "pictureZoom", 125], ["key", "cmd+0"], ["wait", 100], ["expect", "pictureZoom", 100], ["click", 590, 380, "", 2], ["move", 590, 380], ["pinch", 1.0], ["wait", 100], ["expect", "pictureZoom", 200], ["expect", "fontSize", 13], ["drag", 590, 380, 690, 420], ["wait", 100], ["shot", "picture-zoomed"],
        ["open", "pics/tiny.png"], ["until", "8 \u00d7 8  PNG", 3000], ["until", ", pale", 100], ["move", 590, 380], ["pinch", 40.0], ["wait", 200], ["shot", "picture-tiny"],
        ["open", "pics/full.jpg"], ["until", "300 \u00d7 200  JPEG", 3000], ["open", "pics/full.gif"], ["until", "300 \u00d7 200  GIF", 3000], ["open", "pics/full.tiff"], ["until", "300 \u00d7 200  TIFF", 3000], ["open", "pics/full.bmp"], ["until", "300 \u00d7 200  BMP", 3000], ["open", "pics/full.heic"], ["until", "300 \u00d7 200  HEIC", 3000],
        ["open", "pics/broken.png"], ["until", "not a picture", 3000], ["wait", 100], ["shot", "picture-broken"], ["open", "pics/ring.png"], ["key", "cmd+\\"], ["open", "pics/full.jpg"], ["wait", 400], ["shot", "picture-grid"], ["expect", "tabs", 2], ["key", "cmd+f"], ["expect", "focus", "editor"]]),
    "picturesvg": ("pics/plot.svg", ["--light"], [
        ["until", "120 \u00d7 80", 4000], ["wait", 300], ["expect", "pictureZoom", 267], ["shot", "picture-svg"], ["key", "cmd+shift+v"], ["expect", "col", 1], ["key", "cmd+down"], ["expect", "line", 5], ["key", "cmd+k"], ["key", "v"], ["expect", "panes", 2], ["expect", "line", 5], ["wait", 300],
        ["key", "cmd+up"], ["text", "<!-- live -->"], ["wait", 300], ["expect", "dirty", True], ["shot", "picture-beside"], ["key", "cmd+z"], ["key", "cmd+z"], ["key", "cmd+z"], ["key", "cmd+z"], ["expect", "dirty", False], ["key", "cmd+a"], ["text", "<svg"], ["wait", 300], ["shot", "picture-typing"], ["key", "cmd+2"], ["until", "120 \u00d7 80, clear: This is not a complete", 1000], ["key", "cmd+1"], ["key", "cmd+z"], ["leave"]]),
    "folding": (M, [], [
        ["key", "ctrl+g"], ["text", "5"], ["key", "enter"], ["key", "alt+cmd+["], ["expect", "line", 4], ["expect", "folds", "4-5"], ["move", 140, 300], ["wait", 100], ["move", 141, 300], ["wait", 200], ["shot", "folding"],
        ["key", "down"], ["expect", "line", 6], ["key", "up"], ["key", "cmd+x"], ["until", "\"folds\": \"\"", 500], ["key", "cmd+z"], ["key", "cmd+k"], ["key", "cmd+0"], ["until", "\"folds\": \"4-5 ", 500], ["key", "ctrl+g"], ["text", "5"], ["key", "enter"], ["wait", 100], ["expect", "line", 5], ["key", "cmd+k"], ["key", "cmd+j"], ["expect", "folds", ""],
        ["key", "cmd+k"], ["key", "cmd+l"], ["expect", "folds", "4-5"], ["leave"]]),
    # What Vim does with keys is in the engine tests. Here: their order, insert mode with completion, undo, and the prompt
    "vim": (M, [], [
        ["until", "NORMAL", 3000], ["text", "5Gccreturn value +"], ["key", "escape"], ["text", "jo// typed"], ["key", "enter"], ["text", "twice(1)"], ["key", "escape"], ["until", "return value +\\n}\\n// typed\\ntwice(1)\\n", 1000],
        ["text", "u"], ["until", "return value +\\n}\\n\\nint main", 1000], ["text", "u"], ["until", "return value * 2;", 1000], ["expect", "line", 5], ["text", "Vjd"], ["until", "int twice(int value) {\\n\\nint main", 1000], ["text", "ujvee"], ["until", "VISUAL", 500],
        ["wait", 200], ["shot", "vim"], ["key", "escape"], ["text", "gg/Mesh"], ["wait", 100], ["key", "enter"], ["until", "\"line\": 9", 1000], ["text", "ggqqA!"], ["key", "escape"], ["text", "jq3@q"], ["until", "<cstdio>!\\n!\\nint twice(int value) {!\\n    return", 1500],
        ["text", ":%s/!//g"], ["key", "enter"], ["until", "4 replacements", 1000], ["text", "zfzMGzR:q!"], ["key", "escape"], ["key", "escape"], ["text", "gd"], ["key", "cmd+z"], ["wait", 100],
        ["run", "vim.toggle"], ["until", "Vim is off", 1000], ["wait", 200], ["key", "cmd+down"], ["text", "plain dd"], ["until", "plain dd", 1000], ["leave"]]),
    "debugger": ("tools/steps.py", [], [
        ["until", "main", 3000], ["key", "ctrl+g"], ["text", "2"], ["key", "enter"], ["key", "f9"], ["until", "\"marks\": \"2 dot", 1000], ["key", "f5"], ["until", "Stopped at a breakpoint", 6000], ["until", "2/line", 1000], ["until", "steps.py:2/inner", 1000], ["wait", 200], ["shot", "debugger"],
        ["key", "f10"], ["until", "3/line", 2000], ["until", "\"line\": 3", 1000], ["run", "workbench.view.debug.show"], ["text", "x + 1"], ["key", "enter"], ["until", "> x + 1", 2000], ["until", "x + 1 is 42", 1000], ["text", "bad"], ["key", "enter"], ["until", "no such name", 1000],
        ["run", "workbench.debug.viewlet.action.addWatchExpression"], ["until", "Watch which expression?", 1000], ["text", "total"], ["key", "enter"], ["until", "total is 42", 1000], ["key", "f5"], ["until", "all done", 3000], ["until", "\"buttons\": \"Start, Choose\u2026\"", 1000],
        ["key", "f5"], ["until", "Stopped at a breakpoint", 6000], ["key", "shift+f5"], ["until", "\"buttons\": \"Start, Choose\u2026\"", 2000], ["key", "cmd+1"], ["key", "ctrl+g"], ["text", "2"], ["key", "enter"], ["key", "shift+f9"], ["until", "Stop here only if", 1000], ["text", "never"], ["key", "enter"], ["until", "if never", 1000],
        ["key", "cmd+up"], ["key", "enter"], ["until", "steps.py:3", 1000], ["key", "f9"], ["key", "f5"], ["until", "Stopped at a breakpoint", 6000], ["until", "2/line", 1000], ["key", "f5"], ["until", "all done", 3000], ["run", "workbench.debug.viewlet.action.removeAllBreakpoints"], ["until", "\"marks\": \"\"", 1000], ["leave"]]),
    # The same with lldb, where there is one
    "debuglldb": (M, [], [
        ["until", "main", 3000], ["key", "ctrl+g"], ["text", "5"], ["key", "enter"], ["key", "f9"], ["key", "f5"], ["until", "Stopped at a breakpoint", 30000], ["until", "21/value", 5000], ["until", "main.cpp:10/main", 1000], ["wait", 300], ["shot", "debugger-lldb"], ["key", "shift+f11"], ["until", "\"line\": 10", 5000],
        ["key", "f10"], ["until", "42/a", 5000], ["key", "f5"], ["until", "Stopped at a breakpoint", 5000], ["key", "f5"], ["until", "42 4", 5000], ["until", "ended with 0", 5000], ["leave"]]),
    "preview": ("notes/guide.md", [], [
        ["key", "cmd+k"], ["key", "v"], ["until", "guide.md | ", 3000], ["wait", 400], ["shot", "markdown"], ["expect", "file", "guide.md"], ["key", "cmd+up"], ["text", "# New title\n\n"], ["wait", 300], ["key", "cmd+z"], ["key", "cmd+z"], ["key", "cmd+z"],
        ["key", "cmd+down"], ["wait", 500], ["key", "cmd+k"], ["key", "cmd+right"], ["until", "Preview: guide.md", 1000], ["until", "\"page\": \"", 500], ["wait", 200], ["shot", "markdown-end"], ["key", "cmd+w"], ["wait", 200],
        ["until", "\"file\": \"guide.md\"", 1000], ["key", "cmd+shift+v"], ["until", "Preview: guide.md", 1500], ["until", " parts at ", 500], ["key", "cmd+shift+v"], ["until", "\"file\": \"guide.md\"", 1500], ["leave"]]),
    "testpanel": ("checks/test_sums.py", [], [
        ["run", "workbench.view.testing.focus"], ["until", "test_sums.py", 4000], ["until", "test_right", 500], ["key", "cmd+;"], ["key", "f"], ["until", "2 passed, 2 failed", 3000], ["until", "1 != 2", 500], ["wait", 200], ["shot", "tests"],
        ["key", "cmd+1"], ["key", "ctrl+g"], ["text", "6"], ["key", "enter"], ["key", "cmd+;"], ["key", "c"], ["until", "2 passed, 2 failed", 3000], ["run", "testing.showMostRecentOutput"], ["until", "\"file\": \"Test Output\"", 2000], ["key", "cmd+w"],
        ["write", "checks/test_sums.py", "import unittest\n\nclass TestSums(unittest.TestCase):\n    def test_right(self):\n        self.assertEqual(1, 1)\n"], ["wait", 500], ["run", "testing.refreshTests"], ["wait", 200], ["run", "testing.runAll"], ["until", "2 passed", 6000], ["until", "math", 500], ["wait", 200], ["shot", "tests-ctest"], ["leave"]]),
    # Parts of a file: in the file by the caret, on the page of staged changes by its rows
    "gitparts": (M, [], [
        ["until", "\"status\": \"main", 5000], ["until", "Ada Lovelace", 4000], ["run", "git.unstageSelectedRanges"], ["until", "Open the staged changes", 500], ["key", "ctrl+g"], ["text", "8"], ["key", "enter"], ["run", "git.stageSelectedRanges"], ["until", "Staged this part", 4000],
        ["run", "workbench.view.scm"], ["until", "\"panel\": \"Staged Changes: M src/main.cpp | Changes: D README.md, M src/main.cpp\"", 4000], ["expect", "dirty", False], ["click", 60, 193], ["until", "main.cpp (staged)", 3000], ["until", "+3 \u22122", 500], ["wait", 200], ["shot", "git-part"],
        ["click", 60, 271], ["until", "main.cpp (not staged)", 3000], ["until", "+0 \u22121", 500], ["key", "alt+f5"], ["run", "git.stageSelectedRanges"], ["until", "Staged this part", 4000], ["wait", 600],
        ["key", "cmd+w"], ["until", "\"file\": \"main.cpp (staged)\"", 500], ["until", "+3 \u22123", 3000], ["key", "cmd+up"], ["key", "alt+f5"], ["run", "git.unstageSelectedRanges"], ["until", "Unstaged this part", 4000], ["wait", 800], ["key", "cmd+w"], ["expect", "file", "main.cpp"]]),
    "gitbranch": (M, [], [
        ["until", "\"status\": \"main\"", 5000], ["run", "git.branch"], ["until", "Name of the new branch, from main", 1000], ["text", "my idea"], ["key", "enter"], ["until", "\"status\": \"my-idea\"", 5000],
        ["run", "git.checkout"], ["until", "Switch to a branch", 3000], ["until", "Create a New Branch\u2026", 100], ["wait", 200], ["shot", "git-branches"], ["text", "main"], ["key", "enter"], ["until", "\"status\": \"main\"", 5000],
        ["run", "git.deleteBranch"], ["until", "Delete a branch", 3000], ["text", "my-idea"], ["answer", 0], ["key", "enter"], ["until", "Deleted my-idea", 4000],
        ["run", "git.merge"], ["until", "Merge into main", 3000], ["key", "enter"], ["until", "The merge has conflicts", 5000], ["until", "! src/main.cpp", 4000], ["until", "\"after\": \"5 Keep This Side", 3000], ["wait", 400], ["shot", "git-conflict"],
        ["key", "ctrl+shift+g"], ["key", "ctrl+shift+g"], ["key", "cmd+enter"], ["until", "has a conflict", 1000], ["answer", 1], ["run", "git.stage"], ["wait", 300], ["until", "Changes: ! src/main.cpp", 100],
        ["run", "merge-conflict.next"], ["run", "merge-conflict.accept.both"], ["until", "return value * 2;\\n    return value * 3;", 2000], ["expect", "after", ""], ["key", "cmd+z"], ["until", "Keep This Side", 1000], ["run", "merge-conflict.next"], ["run", "merge-conflict.accept.incoming"], ["expect", "after", ""], ["until", "return value * 3;", 100], ["key", "cmd+s"],
        ["run", "git.stage"], ["until", "Staged Changes: M src/main.cpp", 5000], ["until", "Commit 1 Staged File", 100], ["run", "git.commit"], ["until", "Committed the merge", 5000], ["until", "\"panel\": \"No changes:\"", 4000], ["run", "gitlens.showQuickRepoHistory"], ["until", "Merge branch 'other'", 3000]]),
    # The graph and a commit arrive while something is typed into the palette, which keeps the keys
    "gitgraphlate": (M, [], [
        ["until", "\"status\": \"main\"", 5000], ["run", "git.graph"], ["run", "workbench.action.showCommands"], ["until", "[*main \u21911] Newest on main", 5000], ["text", "larger"], ["until", "Larger Text", 1000], ["key", "escape"],
        ["key", "enter"], ["run", "workbench.action.showCommands"], ["until", "\"tabs\": 3", 5000], ["text", "larger"], ["until", "Larger Text", 1000], ["key", "escape"], ["expect", "palette", []], ["key", "cmd+w"], ["expect", "tabs", 2]]),
    "gitgraph": (M, [], [
        ["until", "\"status\": \"main\"", 5000], ["key", "alt+cmd+g"], ["until", "[*main \u21911] Newest on main", 5000], ["until", ">", 100], ["until", "[origin/main] Merge branch 'done'", 100], ["until", "[feature] More", 100], ["until", "[v1] init", 100], ["until", "[stash] ", 100], ["until", "Fetch | Pull | Push \u21911 | New Branch", 1000],
        ["until", "M main.txt", 2000], ["wait", 300], ["shot", "graph"], ["key", "cmd+down"], ["until", "Ada Lovelace", 2000], ["until", "A README.md | A", 2000], ["key", "enter"], ["until", "\"tabs\": 3", 2000], ["key", "cmd+w"],
        ["key", "cmd+f"], ["text", "More feature"], ["key", "enter"], ["key", "escape"], ["until", "M side.txt", 2000], ["wait", 200], ["shot", "graph-found"],
        # what a branch would lose, and nothing happens without a yes
        ["choose", "Delete feature\u2026"], ["answer", 1], ["named", "feature", "right"], ["until", "Delete the branch feature and lose 2 commits? They are on no other branch", 4000], ["wait", 300], ["until", "[feature] More", 100],
        # check out, merge by dragging, branches and tags from the menu
        ["named", "feature", "", 2], ["until", "\"status\": \"feature\"", 5000], ["until", "[*feature]", 4000], ["named", "main \u21911", "", 2], ["until", "\"status\": \"main\"", 5000], ["until", "[*main", 4000],
        ["choose", "Merge feature into main"], ["onto", "feature", "main \u21911"], ["until", "Merged feature", 5000], ["until", "[*main \u21914] Merge branch 'feature'", 5000], ["wait", 300], ["shot", "graph-merged"],
        ["choose", "Create Branch Here\u2026"], ["named", "origin/main"], ["key", "down"], ["run", "git.graph"], ["wait", 100], ["choose", "Rename\u2026"], ["named", "done", "right"], ["until", "New name for done", 2000], ["key", "cmd+a"], ["text", "ready"], ["key", "enter"], ["until", "[ready] Finished work", 5000],
        ["choose", "Delete ready\u2026"], ["answer", 0], ["named", "ready", "right"], ["until", "Deleted ready", 5000], ["until", "2 Finished work", 5000],
        ["choose", "Bring Back and Delete the Stash"], ["named", "stash", "right"], ["until", "Uncommitted changes in 1 file", 5000], ["until", "\"status\": \"main*\"", 100],
        # the remote, which is a folder here
        ["choose", "Push main"], ["named", "main \u21914", "right"], ["until", "[*main] [origin/main] Merge branch 'feature'", 6000]]),
    "gitrebase": (M, [], [
        ["until", "\"status\": \"main\"", 5000], ["key", "alt+cmd+g"], ["until", "[*main \u21911] Newest on main", 5000], ["until", "M main.txt", 2000],
        ["answer", 1], ["choose", "Rebase main onto feature"], ["onto", "main \u21911", "feature"], ["until", "3 commits of main are at the remote already. Rebase anyway?", 4000], ["wait", 300], ["until", "[*main \u21911] Newest on main", 100],
        ["choose", "Rebase feature onto main"], ["onto", "feature", "main \u21911"], ["until", "The rebase has conflicts", 6000], ["until", "A rebase is not finished | Continue | Give Up\u2026", 4000], ["until", "Continue the Rebase, Skip This Commit, Give Up\u2026", 1000],
        ["wait", 300], ["shot", "graph-rebase"], ["key", "cmd+enter"], ["until", "main.txt has a conflict", 2000],
        ["open", "main.txt"], ["run", "git.openMergeEditor"], ["until", "| >open", 5000], ["run", "merge-conflict.accept.both"], ["until", ">left+right", 2000], ["key", "cmd+s"], ["run", "git.stage"], ["until", "Staged Changes: M main.txt", 5000], ["run", "git.commit"],
        ["until", "The rebase is done", 6000], ["until", "\"status\": \"feature\"", 5000], ["key", "alt+cmd+g"], ["until", "0 [*feature] More feature work\\n", 5000], ["until", "0 [main \u21911] Newest on main\\n", 100],
        # moving a branch says what is lost
        ["answer", 1], ["choose", "Move feature Here, Discard the Changes\u2026"], ["write", "main.txt", "typed\n"], ["until", "\"status\": \"feature*\"", 5000], ["until", "Uncommitted changes in 1 file", 4000], ["click", 820, 189, "right"], ["until", "Your uncommitted changes in 1 file are lost", 4000], ["until", "2 commits are on no other branch", 100], ["wait", 300], ["until", "[*feature] More feature work", 100], ["answer", 0], ["click", 820, 189, "right"], ["until", "feature is at", 5000], ["until", "[*feature] [origin/main]", 5000]]),
    # The sides are 21 points a row; a switch is at the right end of a conflict
    "gitmerge": (M, [], [
        ["until", "\"status\": \"main\"", 5000], ["run", "git.merge"], ["until", "Merge into main", 3000], ["key", "enter"], ["until", "The merge has conflicts", 5000], ["until", "! src/main.cpp", 4000], ["run", "git.openMergeEditor"],
        ["until", "This side: main | The other side: other | >open open", 5000], ["wait", 400], ["shot", "merge"],
        ["click", 690, 157], ["until", ">left open", 2000], ["wait", 100], ["click", 1140, 157], ["until", ">left+right open", 2000], ["until", "value * 2;\\n    return value * 3;", 100], ["wait", 100], ["click", 690, 157], ["until", ">right open", 2000], ["key", "cmd+z"], ["until", ">left+right open", 2000],
        ["wait", 200], ["shot", "merge-both"], ["key", "cmd+z"], ["key", "cmd+z"], ["until", ">open open", 2000], ["key", "cmd+shift+z"], ["until", ">left open", 2000],
        ["click", 1100, 421], ["until", "1 conflict is left", 2000], ["click", 1040, 421], ["until", "left >open", 2000], ["wait", 400], ["click", 1140, 304], ["until", "left >right", 2000], ["wait", 200], ["shot", "merge-done"],
        ["key", "home"], ["text", "    // By hand"], ["key", "enter"], ["until", "left >edited", 1000], ["click", 1100, 421], ["until", "main.cpp is solved. Commit to finish the merge", 5000], ["until", "Staged Changes: M src/main.cpp", 5000], ["expect", "dirty", False],
        ["run", "git.commit"], ["until", "Committed the merge", 5000], ["until", "By hand", 100]]),
    "gittree": (M, ["--light"], [["key", "cmd+b"], ["write", "notes/fresh.txt", "x"], ["until", "U notes/fresh.txt", 6000], ["wait", 300], ["shot", "git-tree"], ["key", "ctrl+shift+g"], ["wait", 300], ["shot", "scm-light"]]),
    "treescroll": (M, [], [["run", "workbench.view.explorer"], ["wait", 300]] + [["key", "down"]] * 50 + [["wait", 100], ["until", "\"treeTop\": \"7", 500], ["shot", "treescroll"]]),
    "gitrevert": (M, ["--light"], [
        ["until", "\"status\": \"main", 5000], ["wait", 500], ["key", "cmd+k"], ["key", "cmd+d"], ["until", "main.cpp (changes)", 3000], ["wait", 300], ["shot", "git-light"], ["key", "ctrl+tab"], ["expect", "file", "main.cpp"],
        ["key", "ctrl+g"], ["text", "8"], ["key", "enter"], ["key", "cmd+k"], ["key", "cmd+i"], ["until", "|int main() {|    Mesh m;", 3000], ["wait", 200], ["shot", "git-local"], ["key", "escape"], ["key", "cmd+k"], ["key", "cmd+r"], ["until", "int main() {\\n    Mesh m;\\n", 1000],
        ["key", "cmd+k"], ["key", "cmd+r"], ["until", "no uncommitted change", 500], ["key", "alt+f5"], ["key", "cmd+k"], ["key", "cmd+r"], ["until", "#include <cstdio>", 1000], ["key", "cmd+s"], ["expect", "git", "-" * 15], ["key", "ctrl+tab"], ["until", "No changes since", 1000], ["key", "ctrl+tab"],
        ["key", "cmd+z"], ["wait", 200], ["key", "cmd+k"], ["key", "cmd+b"], ["wait", 400], ["shot", "git-authors"],
        ["key", "ctrl+`"], ["wait", 700], ["text", "git -c user.name=Eve -c user.email=e@x commit -qam 'From outside'"], ["key", "enter"], ["wait", 2500], ["key", "ctrl+`"], ["key", "cmd+k"], ["key", "cmd+h"], ["until", "From outside", 3000]]),
    # The tree takes the left 262 points; src unfolds to main.cpp, mesh.h and shape.h at y = 195, 221 and 247.
    "grid": (M, [], [
        ["key", "cmd+b"], ["wait", 400], ["click", 100, 169], ["wait", 200], ["expect", "grid", "*main.cpp"], ["click", 100, 221], ["expect", "grid", "main.cpp,*mesh.h"], ["key", "cmd+w"],
        ["grab", 100, 221], ["over", 300, 300], ["over", 1100, 400], ["wait", 300], ["shot", "grid-drag"], ["release", 1100, 400], ["expect", "grid", "*main.cpp | *mesh.h"], ["expect", "file", "mesh.h"], ["wait", 50],
        ["drag", 100, 247, 490, 720], ["expect", "grid", "(*main.cpp / *shape.h) | *mesh.h"], ["wait", 50], ["files", "tools/steps.py", 900, 700], ["expect", "grid", "(*main.cpp / *shape.h) | (*mesh.h / *steps.py)"], ["wait", 400], ["shot", "grid"],
        ["grab", 100, 247], ["over", 600, 300], ["key", "escape"], ["release", 1100, 400], ["expect", "grid", "(*main.cpp / *shape.h) | (*mesh.h / *steps.py)"],
        ["key", "cmd+k"], ["key", "cmd+left"], ["expect", "file", "shape.h"], ["key", "cmd+k"], ["key", "cmd+up"], ["expect", "file", "main.cpp"], ["key", "cmd+4"], ["expect", "file", "steps.py"],
        ["text", "x"], ["expect", "dirty", True], ["key", "ctrl+cmd+left"], ["expect", "grid", "(*main.cpp / *shape.h) | mesh.h,*steps.py"], ["expect", "dirty", True], ["key", "cmd+z"], ["expect", "dirty", False],
        ["key", "cmd+1"], ["key", "cmd+w"], ["expect", "grid", "*shape.h | mesh.h,*steps.py"], ["key", "cmd+w"], ["expect", "grid", "mesh.h,*steps.py"]]),
    "gridsession": (M, [], [["key", "cmd+k"], ["key", "cmd+\\"], ["wait", 50], ["open", "src/mesh.h"], ["key", "ctrl+g"], ["text", "3"], ["key", "enter"], ["files", "src/shape.h", 1100, 600], ["wait", 50], ["key", "cmd+2"], ["expect", "grid", "*main.cpp / (main.cpp,*mesh.h | *shape.h)"], ["leave", ""]]),
    "gridtabs": (M, [], [
        ["open", "src/mesh.h"], ["open", "src/shape.h"], ["wait", 200], ["expect", "grid", "main.cpp,mesh.h,*shape.h"], ["shot", "grid-tabs"], ["drag", 624, 20, 440, 20], ["wait", 50], ["expect", "grid", "*mesh.h,main.cpp,shape.h"], ["drag", 709, 20, 1100, 400], ["expect", "grid", "mesh.h,*main.cpp | *shape.h"], ["wait", 50],
        ["key", "cmd+k"], ["key", "cmd+\\"], ["expect", "grid", "mesh.h,*main.cpp | (*shape.h / *shape.h)"], ["wait", 50], ["drag", 590, 300, 300, 300], ["wait", 250], ["shot", "grid-resized"], ["click", 200, 148], ["expect", "file", "main.cpp"], ["click", 420, 148], ["expect", "file", "shape.h"], ["click", 590, 20], ["key", "cmd+f"], ["wait", 200], ["shot", "grid-find"], ["key", "escape"],
        ["key", "cmd+1"], ["key", "ctrl+cmd+left"], ["expect", "grid", "*main.cpp | *mesh.h | (*shape.h / *shape.h)"]]),
    "find": (M, [], [
        ["key", "cmd+f"], ["text", "twice"], ["expect", "find", 3], ["key", "enter"], ["wait", 250], ["shot", "find"], ["key", "escape"], ["key", "alt+cmd+f"], ["text", "twice"], ["key", "tab"], ["text", "thrice"], ["key", "cmd+enter"], ["until", "Replaced 3", 500], ["until", "thrice(21)", 500],
        ["key", "escape"], ["key", "cmd+shift+f"], ["wait", 500], ["text", "needle"], ["until", "\"hits\": 3", 5000], ["wait", 200], ["shot", "search"], ["key", "alt+cmd+c"], ["until", "\"hits\": 2", 5000], ["key", "down"], ["key", "enter"], ["expect", "file", "a.txt"], ["expect", "line", 1], ["expect", "col", 9]]),
    "terminal": (M, [], [
        ["key", "ctrl+`"], ["expect", "focus", "terminal"], ["wait", 700], ["text", "echo $((6*7))-yes; ls"], ["key", "enter"], ["until", "42-yes", 8000], ["until", "README.md", 3000], ["text", "printf '\\033[32mgreen\\033[0m \\033[1;34mblue\\033[0m\\n'"], ["key", "enter"], ["until", "\\ngreen", 8000], ["wait", 400], ["shot", "terminal"],
        # Windows drops what is typed while it still handles Ctrl+C
        ["key", "ctrl+c"], ["key", "ctrl+`"], ["expect", "focus", "editor"], ["key", "ctrl+`"], ["wait", 1000], ["text", "exit"], ["key", "enter"], ["until", "\"focus\": \"editor\"", 5000]]),
    # A program that asks for the mouse gets it; Shift selects text all the same, and so does the shell afterwards
    "terminalmouse": (M, [], [
        ["key", "ctrl+`"], ["wait", 700], ["text", "python3 mouse.py"], ["key", "enter"], ["until", "ready", 8000], ["wait", 200],
        ["click", 300, 600], ["until", "got <0;", 3000], ["until", "m.", 100], ["wait", 100], ["click", 300, 600, "right"], ["until", " <2;", 3000], ["drag", 300, 600, 500, 640], ["until", " <32;", 3000],
        ["move", 300, 610], ["scroll", 0, 60], ["until", " <65;", 3000], ["scroll", 0, -60], ["until", " <64;", 3000], ["shot", "terminal-mouse"],
        ["text", "c"], ["until", "cleared", 3000], ["wait", 100], ["drag", 200, 560, 500, 640, "shift"], ["wait", 200], ["shot", "terminal-mouse-shift"], ["text", "n"], ["until", "events 0", 3000],
        ["text", "k"], ["until", "illed", 5000], ["wait", 300], ["click", 300, 600], ["scroll", 0, 60], ["wait", 200], ["text", "echo $((6*7))-clean"], ["key", "enter"], ["until", "42-clean", 5000], ["shot", "terminal-mouse-killed"]]),
    # Links open with Command or Control and a click, also while a program has the mouse
    "terminallinks": (M, [], [
        ["key", "ctrl+`"], ["wait", 700], ["text", "clear; echo 'https://example.com/a?b=1'"], ["key", "enter"], ["until", "\"terminal\": \"https://example.com/a?b=1\\n", 20000], ["wait", 200],
        ["move", 60, 506], ["wait", 100], ["shot", "terminal-link"], ["click", 60, 506], ["expect", "opened", ""], ["click", 60, 506, "cmd"], ["wait", 100], ["expect", "opened", "https://example.com/a?b=1"], ["expect", "focus", "terminal"]]),
    # The nib command in Nib's terminal: opens in this window, and waits until a file is closed
    "nibcommand": (M, [], [
        ["key", "ctrl+`"], ["wait", 700], ["text", "nib --version"], ["key", "enter"], ["until", "\\nNib ", 20000],
        ["text", "nib src/mesh.h:3"], ["key", "enter"], ["until", "\"file\": \"mesh.h\"", 8000], ["expect", "focus", "editor"], ["shot", "nib-command"],
        ["click", 500, 700], ["expect", "focus", "terminal"], ["text", "nib --wait README.md; echo closed-$((6*7))"], ["key", "enter"], ["until", "\"file\": \"README.md\"", 8000], ["wait", 600], ["expect", "focus", "editor"],
        ["key", "cmd+w"], ["until", "closed-42", 8000], ["until", "\"focus\": \"terminal\"", 3000],
        ["text", "nib nowhere/a.txt"], ["key", "enter"], ["until", "there is no folder", 8000],
        ["text", "nib py"], ["key", "enter"], ["until", "m.py\"", 8000]]),
    "terminalmarked": (M, [], [
        ["key", "ctrl+`"], ["wait", 700], ["text", "python3 links.py"], ["key", "enter"], ["until", "ready", 8000], ["wait", 200],
        ["click", 60, 506, "cmd"], ["expect", "opened", "https://example.com/%C3%BC"], ["move", 62, 506, "cmd"], ["wait", 100], ["shot", "terminal-link-marked"],
        ["click", 60, 522, "cmd"], ["expect", "file", "mesh.h"], ["click", 500, 700], ["until", "got <0;", 3000]]),
    "terminalmove": (M, [], [
        ["key", "ctrl+`"], ["wait", 700], ["expect", "terminals", "1 bottom 288"], ["text", "echo $((6*7))-yes"], ["key", "enter"], ["until", "42-yes", 8000],
        # Taller, shorter, never too small, and the usual height with a double click
        ["drag", 600, 460, 600, 300], ["wait", 100], ["expect", "terminals", "1 bottom 448"], ["shot", "terminal-tall"], ["drag", 600, 300, 600, 400], ["wait", 100], ["expect", "terminals", "1 bottom 348"], ["drag", 600, 400, 600, 755], ["wait", 100], ["expect", "terminals", "1 bottom 90"],
        ["click", 600, 658, "", 2], ["wait", 100], ["expect", "terminals", "1 bottom 288"],
        # To the right by its name. A new one starts at the bottom again
        ["drag", 40, 478, 1100, 200], ["wait", 500], ["expect", "terminals", "1 right 424"], ["expect", "focus", "terminal"], ["until", "42-yes", 500], ["text", "echo $((2+3))-right"], ["key", "enter"], ["until", "5-right", 5000],
        ["drag", 743, 300, 643, 300], ["wait", 100], ["expect", "terminals", "1 right 524"], ["key", "ctrl+shift+`"], ["wait", 700], ["expect", "terminals", "1 bottom 288, 1 right 524"], ["text", "echo $((3+4))-below"], ["key", "enter"], ["until", "7-below", 8000], ["wait", 200], ["shot", "terminal-two"],
        # Beside the names: to the left, where it can be made wider as well. Dropped on itself it stays
        ["drag", 500, 478, 60, 300], ["wait", 500], ["expect", "terminals", "1 left 424, 1 right 524"], ["wait", 100], ["shot", "terminal-sides"], ["drag", 120, 60, 300, 380], ["wait", 200], ["expect", "terminals", "1 left 424, 1 right 524"],
        ["key", "ctrl+`"], ["wait", 300], ["expect", "focus", "editor"], ["key", "ctrl+`"], ["wait", 400], ["expect", "terminals", "1 left 424, 1 right 524"], ["until", "7-below", 500], ["leave"]]),
    # A terminal as a tab: dragged out of its panel to the right half, joined by files, split, moved and closed like one
    "terminalgrid": (M, [], [
        ["key", "ctrl+`"], ["wait", 700], ["text", "echo $((6*7))-yes"], ["key", "enter"], ["until", "42-yes", 8000],
        ["grab", 40, 478], ["over", 500, 300], ["over", 1000, 250], ["wait", 300], ["shot", "terminal-grid-drag"], ["release", 1000, 250], ["wait", 400], ["expect", "grid", "*main.cpp | *terminal"], ["expect", "terminals", "1 in panes"], ["expect", "focus", "terminal"], ["until", "42-yes", 500],
        ["text", "echo $((2+3))-pane"], ["key", "enter"], ["until", "5-pane", 5000], ["key", "cmd+1"], ["expect", "focus", "editor"], ["expect", "file", "main.cpp"], ["key", "cmd+2"], ["expect", "focus", "terminal"],
        # Files join it in the same pane, and the terminal goes on behind them
        ["open", "src/mesh.h"], ["open", "src/shape.h"], ["expect", "grid", "*main.cpp | terminal,mesh.h,*shape.h"], ["expect", "focus", "editor"], ["wait", 200], ["shot", "terminal-grid"], ["key", "ctrl+tab"], ["expect", "focus", "terminal"], ["expect", "grid", "*main.cpp | *terminal,mesh.h,shape.h"], ["until", "5-pane", 500], ["wait", 200], ["shot", "terminal-grid-tabs"],
        ["key", "cmd+p"], ["expect", "focus", "palette"], ["key", "escape"], ["expect", "focus", "terminal"], ["drag", 300, 20, 1000, 400], ["expect", "grid", "terminal,mesh.h,shape.h,*main.cpp"],
        ["key", "cmd+1"], ["key", "ctrl+shift+tab"], ["key", "ctrl+tab"], ["key", "ctrl+tab"], ["expect", "focus", "terminal"], ["expect", "grid", "*terminal,mesh.h,shape.h,main.cpp"],
        # Splitting gives another terminal; the panel is apart from both
        ["key", "cmd+\\"], ["expect", "grid", "*terminal,mesh.h,shape.h,main.cpp | *terminal"], ["wait", 700], ["text", "echo $((3+4))-second"], ["key", "enter"], ["until", "7-second", 8000],
        ["key", "ctrl+`"], ["wait", 700], ["expect", "terminals", "1 bottom 288, 2 in panes"], ["key", "ctrl+`"], ["expect", "focus", "terminal"], ["until", "7-second", 500], ["wait", 400],
        ["key", "cmd+w"], ["expect", "grid", "*terminal,mesh.h,shape.h,main.cpp"], ["expect", "terminals", "1 bottom 288, 1 in panes"], ["until", "5-pane", 500],
        # Back to a panel by its tab, and out of the shell itself
        ["run", "workbench.action.positionPanelRight"], ["expect", "grid", "*mesh.h,shape.h,main.cpp"], ["expect", "terminals", "1 bottom 288, 1 right 424"], ["wait", 400], ["run", "workbench.action.terminal.moveToEditor"], ["expect", "terminals", "1 bottom 288, 1 in panes"], ["until", "5-pane", 500],
        ["text", "exit"], ["key", "enter"], ["until", "\"terminals\": \"1 bottom 288\"", 5000], ["expect", "grid", "mesh.h,*shape.h,main.cpp"], ["expect", "focus", "editor"],
        ["key", "ctrl+`"], ["choose", "New Terminal"], ["wait", 400], ["click", 590, 20, "right"], ["until", "1 in panes", 1000], ["choose", "Close Others"], ["wait", 100], ["run", "workbench.action.closeOtherEditors"], ["expect", "grid", "*terminal"], ["key", "cmd+w"], ["expect", "tabs", 0], ["expect", "terminals", "1 bottom 288"]]),
    # It belongs to its folder, goes on while another one is open, and a new one takes its place at the next start
    "terminalfolder": (M, [], [
        ["run", "workbench.action.createTerminalEditorSide"], ["expect", "grid", "*main.cpp | *terminal"], ["wait", 700], ["text", "echo $((6*7))-yes"], ["key", "enter"], ["until", "42-yes", 8000],
        ["open", "tools"], ["expect", "tabs", 0], ["expect", "terminals", "1 put away"], ["text", "x"], ["open", "../demo"], ["expect", "grid", "*main.cpp | *terminal"], ["until", "42-yes", 500], ["expect", "terminals", "1 in panes"], ["expect", "focus", "terminal"], ["leave"]]),
    "layout": (M, ["--light"], [
        ["key", "cmd+shift+e"], ["expect", "focus", "tree"], ["wait", 400], ["key", "cmd+shift+e"], ["key", "cmd+\\"], ["open", P], ["until", "not assignable", 25000], ["expect", "panes", 2], ["key", "cmd+1"], ["expect", "file", "main.cpp"], ["open", "src/mesh.h"], ["wait", 500], ["shot", "light"],
        ["key", "cmd+b"], ["key", "ctrl+tab"], ["expect", "file", "main.cpp"], ["size", 620, 460], ["wait", 400], ["shot", "small"]]),
    "mouse": (M, [], [
        ["wait", 100], ["click", 400, 148], ["expect", "line", 6], ["click", 400, 148, "alt"], ["click", 400, 211, "alt"], ["expect", "cursors", 2], ["key", "escape"], ["drag", 340, 90, 340, 190], ["key", "backspace"], ["until", "\"dirty\": true", 300], ["scroll", 0, 60], ["wait", 200], ["click", 1100, 720], ["wait", 200], ["state", ""]]),
    "themes": (M, [], [["key", "ctrl+g"], ["text", "10:15"], ["key", "enter"], ["until", "\"status\": \"main", 5000], ["key", "cmd+b"], ["key", "cmd+enter"], ["text", "int n = \"x\"; // note"], ["key", "ctrl+`"], ["until", "annot initialize", 9000], ["wait", 500], ["text", "ls"], ["key", "enter"], ["key", "cmd+1"],
        ["key", "cmd+k"], ["key", "cmd+t"], ["text", "soot"], ["key", "enter"], ["until", "\"theme\": \"Soot\"", 1000], ["wait", 250], ["shot", "theme-soot"], ["key", "cmd+k"], ["key", "cmd+t"], ["text", "fjord"], ["key", "enter"], ["until", "\"theme\": \"Fjord\"", 1000], ["wait", 250], ["shot", "theme-fjord"], ["key", "cmd+k"], ["key", "cmd+t"], ["text", "peat"], ["key", "enter"], ["until", "\"theme\": \"Peat\"", 1000], ["wait", 250], ["shot", "theme-peat"], ["key", "cmd+k"], ["key", "cmd+t"], ["text", "dark 2026"], ["key", "enter"], ["until", "\"theme\": \"Dark 2026\"", 1000], ["wait", 250], ["shot", "theme-dark-2026"], ["dark", 0], ["key", "cmd+k"], ["key", "cmd+t"], ["text", "light 2026"], ["key", "enter"], ["until", "\"theme\": \"Light 2026\"", 1000], ["wait", 250], ["shot", "theme-light-2026"], ]),
    "zoom": (M, [], [["move", 500, 300], ["wheel", 1, "ctrl"], ["expect", "fontSize", 14], ["wheel", 1, "ctrl"], ["expect", "fontSize", 15], ["wheel", -1, "ctrl"], ["expect", "fontSize", 14], ["wheel", -1, ""], ["expect", "fontSize", 14],
        ["wheel", 30, "ctrl", True], ["expect", "fontSize", 15.5], ["pinch", 0.02], ["pinch", 0.02], ["expect", "fontSize", 16], ["pinch", 0.5], ["wait", 200], ["shot", "zoom-big"], ["wait", 500], ["open", "../cfg/settings.json"], ["until", "\\\"editor.fontSize\\\": 24", 1000],
        ["key", "ctrl+tab"], ["pinch", 9], ["expect", "fontSize", 72], ["wait", 50], ["pinch", -0.95], ["expect", "fontSize", 6], ["wait", 50], ["key", "cmd+0"], ["expect", "fontSize", 13], ["wheel", 1, "ctrl"], ["expect", "fontSize", 14]]),
    # Zooming with the pointer below a short text leaves the text where it is.
    "zoomshort": ("notes/a.txt", [], [["move", 500, 600], ["wheel", 1, "ctrl"], ["wait", 50], ["wheel", 1, "ctrl"], ["wait", 100], ["expect", "fontSize", 15], ["expect", "top", 1]]),
    # Each folder has its own tabs. "../demo" is the project itself.
    "folders": (M, [], [["key", "ctrl+g"], ["text", "5"], ["key", "enter"], ["key", "cmd+\\"], ["wait", 50], ["open", "notes/a.txt"], ["expect", "grid", "*main.cpp | main.cpp,*a.txt"],
        ["open", "tools"], ["expect", "grid", ""], ["expect", "tabs", 0], ["open", P], ["expect", "grid", "*steps.py"],
        ["open", "../demo"], ["expect", "grid", "*main.cpp | main.cpp,*a.txt"], ["key", "cmd+1"], ["expect", "file", "main.cpp"], ["expect", "line", 5], ["key", "cmd+2"],
        ["text", "new "], ["answer", 1], ["open", "tools"], ["expect", "file", "a.txt"], ["expect", "dirty", True], ["answer", 2], ["open", "tools"], ["expect", "grid", "*steps.py"], ["wait", 300], ["open", "../demo"], ["expect", "file", "a.txt"], ["expect", "dirty", False],
        ["key", "cmd+shift+f"], ["text", "seconds"], ["until", "\"hits\": 2", 3000], ["open", "src"], ["until", "\"hits\": 0", 3000], ["expect", "tabs", 0], ["wait", 600], ["expect", "hits", 0], ["open", "../demo"], ["until", "\"hits\": 2", 3000], ["leave"]]),
    # Files opened without a folder stay when one is opened.
    "loose": (M, [], [["expect", "grid", "*main.cpp"], ["text", "x"], ["open", "tools"], ["expect", "grid", "*main.cpp"], ["expect", "dirty", True], ["open", P], ["answer", 2], ["open", "src"], ["expect", "tabs", 0]]),
    # Closes normally although a server could not start.
    "noserver": (P, [], [["until", "no-such-server is not installed", 9000]]),
    # The clicked line must still be under the pointer after zooming.
    "anchor": ("new.txt", [], [["clip", "\n".join(f"line {i}" for i in range(1, 401))], ["key", "cmd+v"], ["key", "ctrl+g"], ["text", "200"], ["key", "enter"], ["wait", 500], ["move", 600, 500], ["click", 600, 500], ["key", "end"], ["text", "X"], ["wait", 700],
        *[["wheel", 1, "ctrl"], ["wait", 40]] * 8, ["expect", "fontSize", 21], ["wait", 300], ["click", 600, 500], ["key", "end"], ["text", "Y"], ["until", "XY\\n", 300], ["wait", 700],
        *[["wheel", -1, "ctrl"], ["wait", 40]] * 11, ["expect", "fontSize", 10], ["wait", 300], ["click", 600, 500], ["key", "end"], ["text", "Z"], ["until", "XYZ\\n", 300]]),
    "config": (M, [], [
        ["key", "cmd+,"], ["expect", "file", "settings.json"], ["wait", 200], ["shot", "settings"], ["key", "cmd+a"], ["text", "{\"editor.fontFamily\": \"IBM Plex Mono\", \"editor.fontSize\": 15, \"theme.mode\": \"light\", \"oops\": 1"], ["key", "cmd+s"], ["until", "unknown setting", 1000], ["key", "ctrl+tab"], ["wait", 300], ["shot", "plex"],
        ["key", "cmd+k"], ["key", "cmd+t"], ["text", "spr"], ["key", "enter"], ["wait", 200], ["key", "cmd+="], ["wait", 300], ["shot", "zoomed"]]),
    "fonts": (M, [], [["wait", 200], ["key", "cmd+,"], ["key", "cmd+a"], ["text", "{\"editor.fontFamily\": \"JetBrains Mono\"}"], ["key", "cmd+s"], ["key", "ctrl+tab"], ["key", "cmd+down"], ["text", "// a != b -> c => 漢字 é 👍🏽 \u00fcber"], ["wait", 300], ["shot", "jetbrains"]]),
    "conflict": ("notes/a.txt", [], [
        ["text", "mine "], ["answer", 1], ["key", "cmd+w"], ["expect", "tabs", 1], ["answer", 2], ["key", "cmd+w"], ["expect", "tabs", 0], ["wait", 200], ["shot", "welcome"]]),
    # Ends without a goodbye. The next start has the unsaved text back, also of files that were never saved.
    "crash": (M, [], [
        ["key", "cmd+down"], ["text", "// not saved"], ["key", "cmd+n"], ["text", "a note"], ["key", "enter"], ["text", "\u00e9 \u6f22"], ["wait", 200], ["open", "notes/a.txt"], ["text", "gone "], ["until", "\"kept\": 3", 4000],
        ["key", "cmd+s"], ["until", "\"kept\": 2", 3000], ["write", "py/steps.py", "one = 1\n"], ["open", "py/steps.py"], ["wait", 100], ["text", "zero = 0; "], ["until", "\"kept\": 3", 4000], ["write", "py/steps.py", "other = 2\n"], ["wait", 100],
        ["key", "cmd+1"], ["run", "workbench.action.previousEditor"], ["wait", 1300], ["same", "grid", "g"], ["crash"]]),
    "crashgone": (M, [], [["text", "// x"], ["key", "enter"], ["until", "\"kept\": 1", 4000], ["key", "cmd+s"], ["until", "\"kept\": 0", 3000], ["text", "y"], ["until", "\"kept\": 1", 4000], ["answer", 2], ["key", "cmd+w"], ["wait", 100], ["expect", "tabs", 0], ["wait", 1300], ["crash"]]),
    "crashquit": (M, [], [["text", "// x"], ["until", "\"kept\": 1", 4000], ["answer", 2], ["leave"], ["expect", "kept", -1]]),
    # An open file, one with unsaved text, closed ones with their own line ends, and a notebook
    "replacefiles": ("notes/a.txt", [], [
        ["write", "notes/open.txt", "zig one\nzig zig\n"], ["write", "notes/edited.txt", "a zig\n"], ["write", "notes/shut.txt", "\ufeffzig\r\nlast zig"], ["write", "notes/ziggy.txt", "ziggy\n"],
        ["write", "notes/n.ipynb", json.dumps({"nbformat": 4, "nbformat_minor": 5, "metadata": {}, "cells": [{"cell_type": "code", "id": "a", "metadata": {}, "execution_count": None, "outputs": [], "source": ["zig = 1"]}]})],
        ["open", "notes/open.txt"], ["open", "notes/edited.txt"], ["text", "my zig "], ["wait", 300],
        ["key", "shift+cmd+f"], ["text", "zig"], ["until", "\"hits\": 9", 5000], ["key", "shift+cmd+h"], ["expect", "focus", "searchreplace"], ["text", "zag$1"], ["key", "tab"], ["expect", "focus", "search"], ["key", "alt+cmd+w"], ["until", "\"hits\": 8", 5000], ["wait", 200], ["shot", "replace"],
        # One at a time, in the order of the list
        ["key", "tab"], ["key", "enter"], ["until", "\"replaced\": \"Replaced 1 result in 1 file. 1 file with other changes not saved yet\"", 3000], ["expect", "hits", 7], ["key", "shift+cmd+1"], ["wait", 100], ["expect", "hits", 6], ["expect", "text", "my zag$1 a zag$1\n"], ["expect", "dirty", True],
        ["move", 700, 206], ["wait", 100], ["shot", "replace-hover"],
        # The rest at once, after a question
        ["answer", 1], ["key", "cmd+enter"], ["wait", 200], ["expect", "hits", 6], ["answer", 0], ["key", "cmd+enter"], ["until", "\"replaced\": \"Replaced 6 results in 3 files\"", 5000], ["until", "\"hits\": 0", 5000], ["wait", 200], ["shot", "replace-done"],
        ["key", "escape"], ["open", "notes/open.txt"], ["expect", "text", "zag$1 one\nzag$1 zag$1\n"], ["expect", "dirty", False], ["open", "notes/shut.txt"], ["expect", "text", "zag$1\nlast zag$1"], ["open", "notes/n.ipynb"], ["until", "zag$1 = 1", 1000], ["open", "notes/ziggy.txt"], ["expect", "text", "ziggy\n"],
        # And back, except for what changed since
        ["open", "notes/open.txt"], ["text", "x"], ["run", "search.action.undoReplace"], ["wait", 300], ["until", "Took back the replacement in 2 files. 1 changed since then and stay", 2000], ["expect", "text", "xzag$1 one\nzag$1 zag$1\n"], ["open", "notes/shut.txt"], ["until", "\"text\": \"zig\\nlast zig\"", 3000], ["expect", "dirty", False]]),
    "replaceregex": ("notes/a.txt", [], [
        ["write", "notes/one.txt", "x" * 100 + " f(1, 2) f(3, 4)\nf(5, 6)\n"], ["write", "notes/two.txt", "f(7, 8)\n"], ["wait", 200], ["key", "shift+cmd+h"], ["expect", "focus", "search"], ["key", "alt+cmd+r"], ["text", "f\\((\\d), (\\d)\\)"], ["until", "\"hits\": 4", 5000],
        ["key", "tab"], ["text", "g($2, $1)"], ["wait", 200], ["shot", "replace-regex"],
        # A file that changed after the search keeps what is new in it
        ["write", "notes/two.txt", "new\nf(7, 8)\n"], ["key", "shift+cmd+enter"], ["until", "\"replaced\": \"Replaced 3 results in 1 file\"", 3000], ["expect", "hits", 1], ["key", "enter"], ["until", "\"replaced\": \"Replaced 0 results in 0 files. 1 had changed and stay\"", 3000], ["expect", "hits", 1], ["key", "enter"], ["until", "\"hits\": 0", 3000], ["key", "escape"],
        ["open", "notes/one.txt"], ["expect", "text", "x" * 100 + " g(2, 1) g(4, 3)\ng(6, 5)\n"], ["open", "notes/two.txt"], ["expect", "text", "new\ng(8, 7)\n"]]),
    "assist": ("src/try.cpp", [], [
        # Parameters follow the caret, in another call and out of it
        ["key", "cmd+down"], ["text", "area("], ["until", "\"hint\": \"area(int width, int height) | int width\"", 9000], ["wait", 100], ["shot", "parameters"], ["text", "1, "], ["until", "| int height\"", 3000], ["key", "down"], ["expect", "hint", "area(double radius) | "], ["text", "2"], ["wait", 200], ["expect", "hint", "area(double radius) | "],
        ["key", "up"], ["key", "left"], ["key", "left"], ["key", "left"], ["until", "| int width\"", 3000], ["key", "end"], ["until", "\"hint\": \"\"", 3000], ["key", "left"], ["key", "shift+cmd+space"], ["until", "| int height\"", 3000], ["key", "escape"], ["expect", "hint", ""],
        # Fixes: a chosen one that is asked for in full, one the server carries out itself, and imports
        ["key", "cmd+down"], ["key", "enter"], ["text", "say wrng"], ["until", "No such word", 3000], ["key", "home"], ["key", "cmd+."], ["until", "Fixes and changes", 3000], ["wait", 100], ["shot", "fixes"], ["key", "enter"], ["until", "say wrong", 3000], ["until", "\"problems\": []", 3000],
        ["key", "cmd+."], ["until", "Fixes and changes", 3000], ["text", "sho"], ["key", "enter"], ["until", "HEY say wrong", 3000], ["key", "shift+alt+o"], ["until", "\"text\": \"sorted\\n", 3000],
        # Symbols of the project
        ["key", "cmd+t"], ["text", "are"], ["until", "\"arena\"", 3000], ["expect", "palette", ["area", "area", "arena"]], ["wait", 100], ["shot", "everywhere"], ["key", "backspace"], ["key", "backspace"], ["key", "backspace"], ["text", "vol"], ["until", "\"volume\"", 3000], ["key", "enter"], ["expect", "line", 4], ["expect", "focus", "editor"]]),
    "snippets": ("src/try.cpp", [], [
        ["key", "cmd+a"], ["text", "  forr"], ["wait", 300], ["key", "tab"], ["expect", "text", "  for (auto& item : items) {\n    \n  }"], ["expect", "cursors", 1], ["shot", "snippet"], ["text", "int"], ["key", "tab"], ["text", "x"], ["key", "tab"], ["key", "tab"], ["text", "go();"], ["expect", "text", "  for (int x : items) {\n    go();\n  }"], ["key", "tab"], ["until", "go(); \\n", 500],
        # The same place twice, back again, and undo in one step
        ["key", "cmd+a"], ["text", "for"], ["wait", 300], ["key", "tab"], ["key", "tab"], ["text", "row"], ["expect", "text", "for (int row = 0; row < n; row++) {\n  \n}"], ["key", "shift+tab"], ["text", "long"], ["until", "for (long row = 0; row", 500], ["key", "escape"], ["key", "tab"], ["until", "long  row", 500],
        # From the server, with words to choose from
        ["key", "cmd+a"], ["text", "fil"], ["until", "fill(what", 9000], ["key", "enter"], ["expect", "text", "fill(what, left)"], ["text", "a"], ["key", "tab"], ["wait", 100], ["shot", "choices"], ["key", "down"], ["key", "enter"], ["expect", "text", "fill(a, right)"], ["key", "tab"], ["text", ";"], ["expect", "text", "fill(a, right);"],
        # Your own, from the settings folder, read again when saved
        ["run", "workbench.action.openSnippets"], ["key", "enter"], ["until", "\"file\": \"cpp.json\"", 1000], ["key", "cmd+a"], ["text", "{\"Mine\": {\"prefix\": \"mine\", \"body\": [\"$TM_FILENAME_BASE(${1:x})\"]}}"], ["key", "cmd+s"], ["key", "cmd+w"], ["key", "cmd+a"], ["text", "mine"], ["wait", 300], ["key", "tab"], ["expect", "text", "try(x)"],
        ["key", "cmd+a"], ["run", "editor.action.insertSnippet"], ["text", "namesp"], ["key", "enter"], ["expect", "text", "namespace name {\n\n}"]]),
    "assistreal": (M, [], [
        ["key", "ctrl+g"], ["text", "9"], ["key", "enter"], ["key", "cmd+enter"], ["text", "twice("], ["until", "twice(int", 12000], ["wait", 200], ["shot", "parameters-clangd"], ["text", "4);"], ["until", "\"hint\": \"\"", 3000],
        ["key", "cmd+enter"], ["text", "int bad = 5"], ["until", "at end of declaration", 9000], ["key", "f8"], ["key", "cmd+."], ["until", "nsert ';'", 5000], ["key", "enter"], ["until", "int bad = 5;", 3000]]),
    "replaceleft": ("notes/a.txt", [], [
        ["write", "notes/one.txt", "zig zig zig\n"], ["wait", 200], ["key", "shift+cmd+h"], ["text", "zig"], ["until", "\"hits\": 3", 5000], ["key", "tab"], ["text", "longer"], ["wait", 100], ["move", 500, 241], ["wait", 100], ["click", 972, 241], ["wait", 100], ["expect", "hits", 2],
        ["answer", 0], ["key", "cmd+enter"], ["until", "\"replaced\": \"Replaced 2 results in 1 file\"", 3000], ["wait", 1000], ["expect", "hits", 0], ["key", "escape"], ["open", "notes/one.txt"], ["expect", "text", "longer zig longer\n"]]),
    "replacemouse": ("notes/a.txt", [], [
        ["write", "notes/one.txt", "zig\nzig\nzig\n"], ["write", "notes/two.txt", "zig\nzig\n"], ["wait", 200], ["key", "shift+cmd+f"], ["text", "zig"], ["until", "\"hits\": 5", 5000], ["wait", 100], ["click", 958, 124], ["expect", "focus", "searchreplace"], ["text", "zag"],
        # Leaves out the first, replaces the second, then the other file
        ["click", 972, 216], ["wait", 100], ["expect", "hits", 4], ["click", 931, 216], ["until", "\"replaced\": \"Replaced 1 result in 1 file\"", 3000], ["expect", "hits", 3], ["move", 500, 241], ["wait", 100], ["shot", "replace-file"], ["click", 910, 241], ["until", "\"replaced\": \"Replaced 2 results in 1 file\"", 3000], ["expect", "hits", 1],
        ["click", 899, 163], ["until", "\"replaced\": \"\"", 3000], ["until", "Took back the replacement in 1 file", 1000], ["until", "\"hits\": 4", 3000], ["key", "escape"], ["open", "notes/one.txt"], ["expect", "text", "zig\nzag\nzig\n"], ["open", "notes/two.txt"], ["expect", "text", "zig\nzig\n"]]),
    # Files that come while the folder is being read, which takes long
    "searchlate": ("notes/a.txt", [], [
        ["until", "\"status\": \"main", 8000], ["wait", 1000], ["write", "notes/late.txt", "zig\n"], ["key", "shift+cmd+f"], ["write", "notes/later.txt", "zig\n"], ["text", "zig"], ["until", "\"hits\": 2", 8000]]),
    # A file that comes between opening the search and typing
    "searchnew": ("notes/a.txt", [], [
        ["until", "\"status\": \"main", 8000], ["key", "shift+cmd+f"], ["wait", 1500], ["write", "notes/later.txt", "zig\n"], ["text", "zig"], ["until", "\"hits\": 1", 8000]]),
    "wrap": ("notes/a.txt", [], [
        ["write", "long.txt", LONG], ["open", "long.txt"], ["wait", 200], ["expect", "rows", 6], ["key", "alt+z"], ["wait", 200], ["expect", "rows", 16], ["shot", "wrap"],
        # Up, down, Home and End go by what is seen
        ["key", "down"], ["key", "end"], ["expect", "line", 2], ["expect", "col", 109], ["expect", "row", 2], ["key", "down"], ["expect", "line", 2], ["expect", "row", 3], ["expect", "col", 214],
        ["key", "home"], ["expect", "col", 110], ["expect", "row", 3], ["key", "end"], ["expect", "col", 214], ["key", "end"], ["expect", "col", 424], ["expect", "row", 5],
        ["key", "home"], ["expect", "row", 5], ["key", "home"], ["expect", "col", 5], ["expect", "row", 2], ["key", "cmd+down"], ["expect", "row", 16], ["key", "up"], ["key", "up"], ["expect", "row", 14], ["expect", "line", 4],
        # The mouse finds the row, and a selection covers the parts
        ["click", 230, 93], ["expect", "row", 3], ["expect", "line", 2], ["expect", "col", 113], ["drag", 230, 93, 230, 177], ["wait", 100], ["key", "cmd+c"], ["until", "\"clip\": \"d15 word16", 1000], ["wait", 100], ["shot", "wrap-selected"],
        ["key", "cmd+f"], ["text", "word"], ["until", "\"find\": 60", 2000], ["key", "escape"], ["key", "escape"],
        ["click", 230, 198], ["text", "yy "], ["expect", "rows", 17], ["key", "cmd+z"], ["key", "cmd+z"],
        # A narrower pane has more rows, and each view its own
        ["key", "cmd+\\"], ["wait", 300], ["shot", "wrap-split"], ["same", "line", "l"], ["key", "alt+z"], ["wait", 200], ["expect", "rows", 6], ["key", "cmd+1"], ["wait", 100], ["key", "cmd+up"], ["key", "down"], ["key", "down"], ["expect", "row", 3], ["expect", "line", 2],
        ["text", "Z"], ["key", "cmd+2"], ["expect", "rows", 6], ["until", "    word00 word01 word02 word03 word04 word05 word06 word07 Zword08", 500]]),
    # Scrolling and jumping where most lines are broken; Markdown is broken from the start
    "wrapscroll": ("notes/a.txt", [], [
        ["write", "many.md", "".join(f"{i} " + "some words " * 30 + "\n" for i in range(1, 301))], ["open", "many.md"], ["wait", 200], ["expect", "rows", 1201], ["expect", "row", 1],
        ["key", "ctrl+g"], ["text", "200"], ["key", "enter"], ["wait", 600], ["expect", "line", 200], ["expect", "row", 797], ["shot", "wrap-jump"], ["key", "pagedown"], ["key", "pagedown"], ["wait", 500], ["shot", "wrap-page"],
        ["same", "line", "before"], ["key", "cmd+="], ["key", "cmd+="], ["wait", 400], ["same", "line", "before"], ["shot", "wrap-zoom"], ["key", "cmd+down"], ["wait", 300], ["expect", "line", 301], ["key", "alt+z"], ["wait", 200], ["expect", "rows", 301], ["expect", "row", 301], ["shot", "wrap-off"]]),
    "wrapnotebook": ("notes/a.txt", [], [
        ["write", "n.ipynb", json.dumps({"nbformat": 4, "nbformat_minor": 5, "metadata": {}, "cells": [
            {"cell_type": "code", "id": "a", "metadata": {}, "execution_count": None, "outputs": [], "source": ["x = [" + "1234, " * 60 + "]\n", "y = 2"]},
            {"cell_type": "code", "id": "b", "metadata": {}, "execution_count": None, "outputs": [], "source": ["z = 3"]}]})],
        ["open", "n.ipynb"], ["wait", 400], ["key", "enter"], ["key", "alt+z"], ["wait", 300], ["shot", "wrap-notebook"], ["key", "cmd+up"], ["same", "line", "x"], ["key", "down"], ["same", "line", "x"], ["run", "cursorBottom"], ["expect", "col", 6], ["key", "down"], ["key", "end"], ["expect", "col", 6], ["wait", 200], ["shot", "wrap-notebook2"]]),
}

# Steps for a second start of the same scenario.
# On a stand-in for another computer, with a copy of the project in its home folder
S["ssh"] = (M, [], [
    ["key", "cmd+b"], ["run", "remote.connect"], ["until", "choose a host, or type user@host", 500], ["text", "me@box"], ["until", "\"Connect to me@box\"", 500], ["shot", "ssh-host"], ["answer", 1], ["key", "enter"], ["wait", 1500],
    ["answer", 0], ["run", "remote.connect"], ["text", "me@box"], ["key", "enter"], ["until", "Folder on me@box: ", 20000], ["until", "\"demo\"", 100], ["shot", "ssh-folder"], ["text", "demo"], ["key", "enter"], ["until", "/far/demo\"", 3000], ["key", "enter"],
    ["until", "me@box on", 5000], ["run", "workbench.view.explorer"], ["until", "\"README.md\"", 3000], ["shot", "ssh-tree"],
    ["key", "cmd+p"], ["text", "main.cpp"], ["until", "\"palette\": [\n  \"main.cpp\"", 5000], ["key", "enter"], ["until", "int twice(int value)", 3000], ["text", "// from afar\n"], ["expect", "dirty", True], ["key", "cmd+s"], ["until", "\"dirty\": false", 3000], ["until", "\"git\": \"A-", 8000],
    ["far", "src/main.cpp", "// changed over there\n"], ["until", "// changed over there", 8000],
    ["far", "new.txt", "x"], ["until", "\"new.txt\"", 6000],
    ["key", "cmd+j"], ["wait", 1500], ["text", "echo $((6*7))-$PWD"], ["key", "enter"], ["until", "far/demo", 8000], ["shot", "ssh-terminal"], ["key", "cmd+j"],
    ["key", "cmd+p"], ["text", "steps.py"], ["until", "\"palette\": [\n  \"steps.py\"", 3000], ["key", "enter"], ["until", "class Step", 3000], ["key", "cmd+end"], ["text", "print('sum', 40 + 2)\n"], ["key", "cmd+p"], ["text", "/run"], ["key", "enter"], ["until", "sum 42", 15000], ["expect", "dirty", False], ["shot", "ssh-run"],
    ["run", "workbench.view.testing.focus"], ["text", "# more\n"], ["far", "../cut", ""], ["until", "The connection to me@box is gone", 9000], ["key", "cmd+s"], ["until", "not connected", 1000], ["run", "remote.reconnect"], ["until", "me@box on", 20000], ["key", "cmd+s"], ["until", "\"dirty\": false", 3000], ["expect", "file", "steps.py"],
    ["run", "remote.disconnect"], ["wait", 200], ["expect", "tabs", 0], ["shot", "ssh-off"]])
# Containers: one that is there, and the one a project describes. The stand-in for Docker runs things on this computer
S["boxattach"] = (M, [], [
    ["key", "cmd+b"], ["run", "container.attach"], ["until", "Attach to a container", 9000], ["expect", "palette", ["web", "old"]], ["shot", "box-choose"], ["answer", 1], ["key", "enter"], ["wait", 1500], ["expect", "palette", []],
    ["answer", 0], ["run", "container.attach"], ["until", "Attach to a container", 9000], ["text", "old"], ["key", "enter"], ["until", "Folder on old: ", 20000], ["text", "demo"], ["key", "enter"], ["until", "/far/demo\"", 3000], ["key", "enter"], ["until", "container=old on", 5000],
    ["run", "workbench.view.explorer"], ["until", "\"README.md\"", 3000], ["shot", "box-tree"], ["run", "container.local"], ["until", "is not one of this computer in a container", 500],
    ["key", "cmd+p"], ["text", "main.cpp"], ["until", "\"palette\": [\n  \"main.cpp\"", 5000], ["key", "enter"], ["until", "int twice(int value)", 3000], ["text", "// in here\n"], ["key", "cmd+s"], ["until", "\"dirty\": false", 3000],
    ["run", "container.stop"], ["until", "Stopped old", 9000], ["expect", "tabs", 0]])
S["boxproject"] = (M, [], [
    ["until", "This folder has a dev container", 3000], ["wait", 300], ["answer", 1], ["run", "container.reopen"], ["until", "Runs in the container:\\necho once for $BOX_USER >> made.txt\\necho started $MORE >> made.txt\\n", 500], ["until", "is made from made, and can change the files in", 500], ["wait", 300],
    ["answer", 0], ["run", "container.reopen"], ["until", " on\"", 30000], ["until", "\"README.md\"", 5000], ["shot", "box-project"],
    ["key", "cmd+p"], ["text", "made.txt"], ["until", "\"palette\": [\n  \"made.txt\"", 5000], ["key", "enter"], ["until", "once for dev\\nstarted 34\\n", 3000],
    ["key", "cmd+p"], ["text", "steps.py"], ["until", "\"palette\": [\n  \"steps.py\"", 3000], ["key", "enter"], ["until", "class Step", 3000], ["key", "cmd+end"], ["text", "import os; print('in', os.environ['BOX_USER'])\n"], ["key", "cmd+p"], ["text", "/run"], ["key", "enter"], ["until", "in dev", 15000], ["shot", "box-run"],
    ["far", "../cut", ""], ["until", "is gone", 9000], ["until", " on\"", 20000],
    ["run", "container.rebuild"], ["until", " on\"", 30000], ["wait", 1500], ["until", " on\"", 20000],
    ["run", "container.local"], ["wait", 300], ["until", "\"status\": \"main", 5000], ["run", "container.reopen"], ["until", " on\"", 20000]])
# A terminal that was open before stays on this computer, and the panel shows one in the container
S["boxterminal"] = (M, [], [
    ["key", "cmd+j"], ["wait", 1200], ["text", "echo $((6*7))-$BOX_USER-here"], ["key", "enter"], ["until", "42--here\\n", 9000],
    ["answer", 0], ["run", "container.reopen"], ["until", " on\"", 30000], ["expect", "terminals", "2 bottom 288"], ["wait", 1200], ["shot", "box-terminals"],
    ["key", "cmd+j"], ["key", "cmd+j"], ["expect", "terminals", "2 bottom 288"], ["text", "echo $((6*7))-$BOX_USER-there"], ["key", "enter"], ["until", "42-dev-there\\n", 9000],
    ["key", "cmd+j"], ["run", "container.local"], ["wait", 300], ["key", "cmd+j"], ["until", "42--here\\n", 1000], ["expect", "terminals", "2 bottom 288"]])
S["boxfails"] = (M, [], [
    ["answer", 0], ["wait", 300], ["run", "container.reopen"], ["until", "Building the image did not work: ERROR: failed to build: no such thing", 20000], ["shot", "box-fails"], ["run", "container.log"], ["until", "Step 1/2 : FROM debian", 3000], ["expect", "file", "container.log"],
    ["write", ".devcontainer/Dockerfile", "FROM debian\n"], ["run", "container.reopen"], ["until", " on\"", 30000]])
S["boxnew"] = (M, [], [
    ["answer", 0], ["run", "container.reopen"], ["until", "Which image is the container made from?", 9000], ["shot", "box-image"], ["text", "far"], ["until", "\"Use far\"", 500], ["key", "enter"], ["until", "devcontainer.json", 3000], ["expect", "file", "devcontainer.json"]])
# With the real Docker, only where NIB_DOCKER_IMAGE names an image: built from a Dockerfile, and as a service of Compose
REAL = [["until", "This folder has a dev container", 3000], ["wait", 300], ["answer", 0], ["run", "container.reopen"], ["until", " on\"", 100000], ["until", "\"README.md\"", 9000],
    ["key", "cmd+p"], ["text", "made.txt"], ["until", "\"palette\": [\n  \"made.txt\"", 9000], ["key", "enter"], ["until", "built\\nLinux\\n", 5000], ["key", "cmd+end"], ["text", "from nib\n"], ["key", "cmd+s"], ["until", "\"dirty\": false", 5000],
    ["key", "cmd+j"], ["wait", 1500], ["text", "echo $((6*7))-$(uname) && cat made.txt"], ["key", "enter"], ["until", "42-Linux\\n", 9000], ["until", "from nib\\n", 1000], ["shot", "box-real"], ["key", "cmd+j"],
    ["key", "shift+cmd+f"], ["text", "from nib"], ["until", "\"hits\": 1", 9000], ["key", "escape"], ["write", "outside.txt", "x"], ["until", "\"outside.txt\"", 9000]]
S["boxreal"] = (M, [], REAL + [["run", "container.rebuild"], ["until", "\"remote\": \"container=", 1000], ["until", "Building the image", 9000], ["until", " on\"", 100000], ["wait", 1500], ["until", " on\"", 100000], ["run", "container.stop"], ["until", "Stopped nib-demo", 30000]])
S["boxcompose"] = (M, [], REAL + [["run", "container.stop"], ["until", "Stopped nib-demo", 30000], ["wait", 200], ["run", "workbench.action.openRecent"], ["wait", 300], ["key", "enter"], ["until", " on\"", 60000]])
# A password, what was not saved when the connection was lost, and the same again after a start
S["sshlost"] = (M, [], [
    ["answer", 0], ["run", "remote.connect"], ["text", "asks"], ["key", "enter"], ["until", "me@asks's password:", 20000], ["key", "escape"], ["wait", 800],
    ["run", "remote.connect"], ["text", "asks"], ["key", "enter"], ["until", "me@asks's password:", 20000], ["text", "open sesame"], ["shot", "ssh-password"], ["key", "enter"], ["until", "Folder on asks: ", 20000], ["text", "demo"], ["key", "enter"], ["until", "/far/demo\"", 3000], ["key", "enter"], ["until", "asks on", 5000],
    ["key", "cmd+p"], ["text", "main.cpp"], ["until", "\"palette\": [\n  \"main.cpp\"", 5000], ["key", "enter"], ["until", "int twice(int value)", 3000], ["text", "// kept\n"], ["far", "../cut", ""], ["until", "The connection to asks is gone", 9000], ["key", "cmd+s"], ["until", "Cannot save main.cpp: not connected", 1000], ["expect", "dirty", True], ["shot", "ssh-lost"],
    ["until", "cannot connect to asks again without asking you", 9000], ["expect", "palette", []], ["expect", "dirty", True], ["wait", 1500], ["crash"]])
# Git, files and pictures on one that is 40 ms away
S["sshgit"] = (M, [], [
    ["answer", 0], ["run", "remote.connect"], ["text", "slow"], ["key", "enter"], ["until", "Folder on slow: ", 20000], ["text", "demo"], ["key", "enter"], ["until", "/far/demo\"", 3000], ["key", "enter"], ["until", "slow on", 5000], ["until", "\"README.md\"", 3000],
    ["key", "cmd+p"], ["text", "main.cpp"], ["wait", 1200], ["key", "enter"], ["until", "int twice(int value)", 3000], ["text", "// far\n"], ["key", "cmd+s"], ["until", "\"dirty\": false", 3000],
    ["key", "ctrl+shift+g"], ["until", "Changes: M src/main.cpp", 8000], ["shot", "ssh-git"], ["text", "From afar"], ["key", "cmd+enter"], ["until", "No changes", 9000], ["key", "alt+cmd+g"], ["until", "Commit Graph", 9000], ["until", "From afar", 9000], ["until", "Fetch | Pull", 9000], ["shot", "ssh-graph"], ["key", "cmd+w"], ["expect", "file", "main.cpp"],
    ["run", "workbench.view.explorer"], ["wait", 300], ["key", "down"], ["until", "\"treeSel\": \"src/mesh.h\"", 500], ["run", "deleteFile"], ["until", "D src/mesh.h", 6000],
    ["key", "shift+cmd+f"], ["text", "twice"], ["wait", 3000], ["shot", "ssh-search"], ["until", "\"hits\": 3", 100]])
# What somebody else does there: new files, changed ones, and those that changed while there was no connection
S["sshchanges"] = (M, [], [
    ["answer", 0], ["run", "remote.connect"], ["text", "box"], ["key", "enter"], ["until", "Folder on box: ", 20000], ["text", "demo"], ["key", "enter"], ["until", "/far/demo\"", 3000], ["key", "enter"], ["until", "box on", 5000],
    ["key", "cmd+p"], ["text", "main.cpp"], ["until", "\"palette\": [\n  \"main.cpp\"", 5000], ["key", "enter"], ["until", "int twice(int value)", 3000],
    ["far", "tools/brand.txt", "needle here\n"], ["key", "cmd+p"], ["text", "brand"], ["until", "\"palette\": [\n  \"brand.txt\"", 3000], ["key", "enter"], ["until", "needle here", 3000], ["expect", "file", "brand.txt"],
    ["far", "tools/brand.txt", "needle, needle\n"], ["until", "needle, needle", 4000],
    ["key", "shift+cmd+f"], ["text", "needle"], ["until", "\"hits\": 5", 4000], ["shot", "ssh-found"], ["key", "escape"],
    ["far", "../down", "x"], ["far", "../cut", ""], ["until", "The connection to box is gone", 9000], ["key", "shift+cmd+f"], ["text", "needle"], ["wait", 400], ["expect", "hits", 0], ["shot", "ssh-search-lost"], ["key", "escape"],
    ["key", "cmd+p"], ["text", "steps"], ["until", "\"palette\": [\n  \"steps.py\"", 1000], ["key", "escape"],
    ["far", "tools/brand.txt", "while away\n"], ["wait", 2500], ["until", "box lost", 2000], ["shot", "ssh-again"], ["far", "../down", ""], ["until", "box on", 20000], ["until", "Connected to box again", 4000], ["until", "while away", 4000], ["expect", "dirty", False], ["expect", "file", "brand.txt"],
    # And once more: every loss starts from the beginning
    ["far", "../cut", ""], ["until", "The connection to box is gone", 9000], ["until", "Connected to box again", 9000]])
# Languages: the servers and linters over there, also after the connection was gone
S["sshlang"] = (M, [], [
    ["answer", 0], ["run", "remote.connect"], ["text", "box"], ["key", "enter"], ["until", "Folder on box: ", 20000], ["text", "demo"], ["key", "enter"], ["until", "/far/demo\"", 3000], ["key", "enter"], ["until", "box on", 5000],
    ["key", "cmd+p"], ["text", "try.py"], ["until", "\"palette\": [\n  \"try.py\"", 5000], ["key", "enter"], ["until", "\"file\": \"try.py\"", 5000], ["until", "imported but unused", 20000], ["until", "not assignable", 20000], ["wait", 200], ["shot", "ssh-problems"],
    ["key", "cmd+down"], ["text", "twi"], ["until", "\"twice", 9000], ["key", "escape"], ["key", "cmd+z"], ["key", "ctrl+g"], ["text", "6:12"], ["key", "enter"], ["key", "f12"], ["until", "\"line\": 4,", 5000], ["expect", "file", "try.py"], ["until", "\"dirty\": false", 2000],
    ["key", "shift+alt+f"], ["until", "print(twice(x))", 5000], ["expect", "file", "try.py"], ["key", "cmd+s"], ["until", "\"dirty\": false", 2000],
    ["far", "../cut", ""], ["until", "The connection to box is gone", 9000], ["run", "remote.reconnect"], ["until", "box on", 20000], ["key", "cmd+down"], ["text", "y: int = 'b'"], ["until", "10 Pyright", 20000],
    ["key", "cmd+p"], ["text", "shapes.lisp"], ["until", "\"palette\": [\n  \"shapes.lisp\"", 5000], ["key", "enter"], ["until", "\"file\": \"shapes.lisp\"", 5000], ["until", "unused", 15000], ["key", "cmd+t"], ["text", "repo"], ["until", "\"report\"", 5000], ["key", "escape"],
    ["key", "cmd+p"], ["text", "shape.h"], ["until", "\"palette\": [\n  \"shape.h\"", 5000], ["key", "enter"], ["until", "\"file\": \"shape.h\"", 5000], ["until", "annot initialize", 20000]])
# Tests, the debugger and notebooks
S["sshrun"] = (M, [], [
    ["answer", 0], ["run", "remote.connect"], ["text", "box"], ["key", "enter"], ["until", "Folder on box: ", 20000], ["text", "demo"], ["key", "enter"], ["until", "/far/demo\"", 3000], ["key", "enter"], ["until", "box on", 5000],
    ["key", "cmd+p"], ["text", "test_sums.py"], ["until", "\"palette\": [\n  \"test_sums.py\"", 5000], ["key", "enter"], ["until", "\"file\": \"test_sums.py\"", 5000], ["run", "workbench.view.testing.focus"], ["until", "test_right", 5000], ["run", "testing.runAll"], ["until", "3 passed, 3 failed", 15000], ["until", "1 != 2", 500], ["wait", 200], ["shot", "ssh-tests"], ["expect", "file", "test_sums.py"],
    ["key", "cmd+p"], ["text", "steps.py"], ["until", "\"palette\": [\n  \"steps.py\"", 5000], ["key", "enter"], ["until", "\"file\": \"steps.py\"", 5000], ["key", "ctrl+g"], ["text", "2"], ["key", "enter"], ["key", "f9"], ["until", "\"marks\": \"2 dot", 1000], ["key", "f5"], ["until", "Stopped at a breakpoint", 9000], ["until", "steps.py:2/inner", 2000], ["until", "\"line\": 2,", 2000], ["expect", "file", "steps.py"], ["wait", 200], ["shot", "ssh-debug"], ["key", "f5"], ["until", "all done", 3000],
    ["key", "cmd+p"], ["text", "small.ipynb"], ["until", "\"palette\": [\n  \"small.ipynb\"", 5000], ["key", "enter"], ["until", "\"file\": \"small.ipynb\"", 5000], ["run", "notebook.execute"], ["until", "=> hi", 20000], ["until", "x + 1 => 21", 5000], ["wait", 200], ["shot", "ssh-notebook"],
    ["far", "../cut", ""], ["until", "The connection to box is gone", 9000], ["until", "\"kernel\": \"off\"", 2000], ["leave"]])
# From a terminal: nib ssh with a folder in the home folder there, a file with a line, no folder, and what does not exist
S["sshcommand"] = (M, [], [
    ["answer", 0], ["key", "ctrl+`"], ["wait", 1500], ["text", "nib ssh box:demo"], ["key", "enter"], ["until", "box on", 20000], ["until", "\"README.md\"", 5000], ["shot", "ssh-command"],
    ["address", "box:~/demo/src/main.cpp:4"], ["until", "\"file\": \"main.cpp\"", 5000], ["expect", "line", 4],
    ["address", "box:~/demo/nothing"], ["until", "There is no ", 5000], ["until", "/demo/nothing on box", 100],
    ["address", "me@box"], ["until", "Folder on me@box: ", 20000], ["key", "escape"], ["until", "box on", 100]])
# What the command hands to a Nib that it starts
S["sshstart"] = ("nib-ssh://box/~/demo", [], [["answer", 0], ["until", "box on", 20000], ["until", "\"README.md\"", 5000], ["expect", "tabs", 0]])
S["sshoffline"] = S["sshlost"]  # and the person does not connect when Nib starts again
AGAIN = {"sshoffline": [
        ["until", "me@asks's password:", 20000], ["key", "escape"], ["until", "// kept", 3000], ["expect", "dirty", True], ["expect", "file", "main.cpp"], ["shot", "ssh-offline"]],
    "sshlost": [
        ["until", "me@asks's password:", 20000], ["text", "open sesame"], ["key", "enter"], ["until", "asks on", 20000], ["until", "// kept", 5000], ["expect", "dirty", True], ["expect", "file", "main.cpp"], ["key", "cmd+s"], ["until", "\"dirty\": false", 3000]],
    "crash": [
        ["wait", 300], ["expect", "file", "a.txt"], ["until", "Restored the unsaved changes in 3 files. steps.py changed on disk", 500], ["shot", "crash"], ["key", "ctrl+1"], ["expect", "file", "main.cpp"], ["expect", "dirty", True], ["until", "}\\n// not saved", 500],
        ["key", "cmd+z"], ["expect", "dirty", False], ["key", "shift+cmd+z"], ["expect", "dirty", True], ["key", "cmd+s"], ["expect", "dirty", False],
        ["expect", "grid", "*main.cpp,a.txt,untitled-1,steps.py"], ["key", "ctrl+3"], ["until", "a note\\n\u00e9 \u6f22", 500], ["expect", "line", 2], ["expect", "dirty", True],
        # The file changed after the crash. What was typed comes back, and saving asks first
        ["key", "ctrl+4"], ["until", "zero = 0; one = 1", 500], ["answer", 1], ["key", "cmd+s"], ["expect", "dirty", True], ["answer", 0], ["key", "cmd+s"], ["expect", "dirty", False], ["wait", 2200], ["expect", "kept", 1], ["shot", "crash2"]],
    "crashgone": [["wait", 300], ["expect", "tabs", 0], ["expect", "toast", ""]], "crashquit": [["wait", 300], ["expect", "file", "main.cpp"], ["expect", "dirty", False], ["expect", "toast", ""]],
    "terminalfolder": [["wait", 300], ["expect", "grid", "*main.cpp | *terminal"], ["expect", "focus", "terminal"], ["wait", 700], ["text", "echo $((2+3))-again"], ["key", "enter"], ["until", "5-again", 8000]], "terminalmove": [["key", "ctrl+`"], ["wait", 500], ["expect", "terminals", "1 bottom 288"], ["drag", 40, 478, 1100, 200], ["wait", 400], ["expect", "terminals", "1 right 524"]], "folders": [["wait", 300], ["expect", "grid", "*main.cpp | main.cpp,*a.txt"], ["open", "tools"], ["expect", "grid", "*steps.py"], ["open", "../demo"], ["expect", "grid", "*main.cpp | main.cpp,*a.txt"]], "picturesvg": [["until", "Q40 0 60", 500], ["expect", "panes", 2], ["key", "cmd+2"], ["until", "120 \u00d7 80", 3000]], "gridsession": [["wait", 300], ["expect", "grid", "*main.cpp / (main.cpp,*mesh.h | *shape.h)"], ["expect", "file", "mesh.h"], ["expect", "line", 3]]}


# ---- Windows and Linux: the scenarios are written with the Mac's shortcuts.
KEYS = {"alt+cmd+[": "ctrl+shift+[", "alt+cmd+]": "ctrl+shift+]", "ctrl+1": "alt+1", "ctrl+2": "alt+2", "ctrl+3": "alt+3", "ctrl+4": "alt+4", "cmd+up": "ctrl+home", "cmd+down": "ctrl+end", "cmd+backspace": "delete", "ctrl+-": "alt+left", "ctrl+shift+-": "alt+right", "alt+cmd+f": "ctrl+h", "alt+cmd+c": "alt+c", "alt+cmd+w": "alt+w", "alt+cmd+r": "alt+r", "ctrl+cmd+left": "ctrl+alt+left"}
# Need programs or a sandbox that are not there.
MAC_ONLY = {"notebookfilm", "notebookfilmfile", "notebookfilmrun", "lisp", "latex", "texpreview", "notebookmaths", "notebookmathsmd"} | ({"terminalmouse", "terminalmarked", "debuglldb"} if WINDOWS else set())
# What a scenario cannot do without, where not everything is installed
NEEDS = {"debuglldb": "c++", "lisp": "sbcl", "latex": "chktex", "texpairs": "digestif", "texpreview": "pdflatex", "notebookmaths": "pdflatex", "notebookmathsmd": "pdflatex"}
# Steps that differ, by scenario: what is there, what takes its place.
INSTEAD = {
    "boxterminal": [(["text", "echo $((6*7))-$BOX_USER-here"], [["text", "echo \"$(6*7)-$env:BOX_USER-here\""]]), (["text", "echo $((6*7))-$BOX_USER-there"], [["text", "echo \"$(6*7)-$env:BOX_USER-there\""]])],
    "ssh": [(["text", "echo $((6*7))-$PWD"], [["text", "echo \"$(6*7)-$PWD\""]]), (["until", "far/demo", 8000], [["until", "42-C:" if WINDOWS else "far/demo", 26000]])],
    "typing": [(["key", "ctrl+k"], [])],
    "filepick": [(["key", "shift+alt+cmd+c"], [["key", "ctrl+shift+alt+c"]])],
    "filekeys": [(["key", "cmd+down"], [["key", "ctrl+down"]]), (["key", "alt+cmd+c"], [["key", "shift+alt+c"]]), (["key", "shift+alt+cmd+c"], [["key", "ctrl+shift+alt+c"]])],
    # Ctrl+W and Ctrl+\ belong to the shell there
    "terminalgrid": [(["key", "cmd+w"], [["run", "workbench.action.closeActiveEditor"]]), (["key", "cmd+\\"], [["run", "workbench.action.splitEditor"]]), (["text", "echo $((6*7))-yes"], [["text", "echo \"$(6*7)-yes\""]]), (["text", "echo $((2+3))-pane"], [["text", "echo \"$(2+3)-pane\""]]), (["text", "echo $((3+4))-second"], [["text", "echo \"$(3+4)-second\""]])],
    "terminalfolder": [(["text", "echo $((6*7))-yes"], [["text", "echo \"$(6*7)-yes\""]]), (["text", "echo $((2+3))-again"], [["text", "echo \"$(2+3)-again\""]])],
    "terminalmove": [(["text", "echo $((6*7))-yes"], [["text", "echo \"$(6*7)-yes\""]]), (["text", "echo $((2+3))-right"], [["text", "echo \"$(2+3)-right\""]]), (["text", "echo $((3+4))-below"], [["text", "echo \"$(3+4)-below\""]])],
    "terminal": [(["text", "echo $((6*7))-yes; ls"], [["text", "echo \"$(6*7)-yes\"; ls"]]), (["text", "printf '\\033[32mgreen\\033[0m \\033[1;34mblue\\033[0m\\n'"], [["text", "Write-Host green -ForegroundColor Green"]])],
    "texpairs": [(["text", "\\begin{enu"], [["text", "\\begin{enumerate}"]]), (["until", "\"enumerate", 9000], []), (["key", "tab"], [])],  # the list of names comes with TeX
    "gitrevert": [(["wait", 2500], [["wait", 9000]])],
    "picture": [(["open", "pics/full.heic"], []), (["until", "300 \u00d7 200  HEIC", 3000], [])],
}
if not WINDOWS:
    INSTEAD["picture"].append((["until", "300 \u00d7 200  TIFF", 3000], [["until", "cannot read TIFF pictures", 3000]]))


def patient(s):
    return ["until", s[1], (s[2] if len(s) > 2 else 8000) * 3 + 2000]


def for_ctrl(name, steps):
    out, chord = [], False
    for s in steps:
        for old, new in INSTEAD.get(name, []):
            if s == old and (WINDOWS or not (s[0] == "text" and s[1].startswith(("echo", "printf")))):  # what is typed there is for PowerShell
                out += new
                break
        else:
            if s[0] == "key":
                k = s[1] if chord else KEYS.get(s[1], s[1])
                s = ["key", k.replace("cmd+", "ctrl+")]
                chord = s[1] == "ctrl+k" and not chord
            elif s[0] == "until":
                s = patient(s)
            out.append(s)
    return out


def png_bytes(w, h, at):
    rows = b"".join(b"\0" + b"".join(bytes(at(x, y)) for x in range(w)) for y in range(h))
    part = lambda k, d: struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + part(b"IDAT", zlib.compress(rows)) + part(b"IEND", b"")


def pictures(proj):
    """Writes a see-through PNG, and the same in other formats."""
    def png(path, w, h, at):
        with open(path, "wb") as f:
            f.write(png_bytes(w, h, at))
    os.makedirs(proj + "/pics")
    png(proj + "/pics/ring.png", 600, 400, lambda x, y: (30, 90, 200, 255) if 100 < ((x - 300) ** 2 + (y - 200) ** 2) ** 0.5 < 160 else (0, 0, 0, 0))
    png(proj + "/pics/tiny.png", 8, 8, lambda x, y: (250, 240, 200, 255) if (x + y) % 2 else (0, 0, 0, 0))
    png(proj + "/pics/full.png", 300, 200, lambda x, y: (x * 255 // 300, y * 255 // 200, 120, 255))
    if not WINDOWS and not REAL_MAC:
        from PIL import Image
        p = Image.open(proj + "/pics/full.png").convert("RGB")
        for ext in ("jpg", "gif", "tiff", "bmp"):
            p.save(proj + "/pics/full." + ext)
    if WINDOWS:
        full = proj.replace("/", "\\") + "\\pics\\full."
        make = "Add-Type -AssemblyName System.Drawing; $p = [System.Drawing.Image]::FromFile('" + full + "png');" + "".join(f"$p.Save('{full}{ext}', [System.Drawing.Imaging.ImageFormat]::{kind});" for kind, ext in (("Jpeg", "jpg"), ("Gif", "gif"), ("Tiff", "tiff"), ("Bmp", "bmp")))
        subprocess.run(["powershell", "-NoProfile", "-Command", make], check=True, capture_output=True)
    for kind, ext in () if not REAL_MAC else (("jpeg", "jpg"), ("gif", "gif"), ("tiff", "tiff"), ("bmp", "bmp"), ("heic", "heic")):
        subprocess.run(["sips", "-s", "format", kind, proj + "/pics/full.png", "--out", proj + "/pics/full." + ext], check=True, capture_output=True)
    with open(proj + "/pics/broken.png", "w") as f:
        f.write("not a picture")
    with open(proj + "/pics/plot.svg", "w", newline="\n") as f:
        f.write(SVG)


INTRO = """# Measuring *fast*
Some **bold**, `code`, a [link](https://example.com), $e^{i\\pi}$ and a line that is long enough to need a second one when the window is not very wide, which it is not here.

- first
- second with `x = 1`
  1. nested
- [x] done
- [ ] open

| name | value |
|:-----|------:|
| a    |     1 |
| long name | 2.5 |

> Quoted text

```python
def f(x):
    return x + 1  # one more
```
"""

MATHS = r'''# Fourier series
Euler found $e^{i\pi} + 1 = 0$, and with $\frac{a}{b}$ or $\sum_{k=1}^{n} k^2$ in the text the lines stay in order. It costs $5 and $6, and `$code$` stays code. With α: $α_1 ≤ \vect{x}$. A broken one, $x + \nosuch$, shows its source.

$$
\hat f(\xi) = \int_{-\infty}^{\infty} f(x)\, e^{-2\pi i x \xi}\,dx
$$

- a list with $\mathbf{A}\mathbf{x} = \lambda\mathbf{x}$

| name | value |
|:-----|------:|
| area | $\pi r^2$ |

\begin{align}
\nabla \cdot \mathbf{E} &= \frac{\rho}{\varepsilon_0} \label{gauss} \\
\nabla \times \mathbf{B} &= \mu_0 \mathbf{J} \tag{2}
\end{align}
'''

SUMS = """import unittest


class TestSums(unittest.TestCase):
    def test_right(self):
        self.assertEqual(1, 1)

    def test_wrong(self):
        self.assertEqual(1, 2)

    def test_breaks(self):
        {}["missing"]

    def test_fine(self):
        pass
"""

MOUSE = r'''import os, sys, tty
tty.setraw(0)
say = lambda s: os.write(1, s.encode() + b"\r\n")
say("\x1b[?1002h\x1b[?1006hready")
events = 0
while True:
    s = os.read(0, 1000).decode()
    if s == "k":
        os.kill(os.getpid(), 9)
    elif s == "n":
        say(f"events {events}")
    elif s == "c":
        events = 0
        say("\x1b[2J\x1b[Hcleared")
    else:
        events += 1
        say("got " + s.replace("\x1b[", " ").strip() + ".")
'''


LINKS = MOUSE.replace('ready")', '\\x1b[2J\\x1b[H\\x1b]8;;https://example.com/\u00fc\\x07click here\\x1b]8;;\\x07")\nsay("\\x1b]8;;file://host" + os.getcwd() + "/src/mesh.h\\x07the file\\x1b]8;;\\x07 ready")')


def notebook(cells, minor=5):
    """The text of a file, just as Jupyter writes it."""
    out = []
    for i, (kind, source, *more) in enumerate(cells):
        c = {"cell_type": kind, "id": f"cell-{i}", "metadata": {}, "source": source.splitlines(True)}
        if kind == "code":
            c["execution_count"], c["outputs"] = more[0] if more else None, more[1] if len(more) > 1 else []
        out.append(c)
    meta = {"kernelspec": {"display_name": "Python 3", "language": "python", "name": "python3"}, "language_info": {"name": "python", "version": "3.12.1"}}
    return json.dumps({"cells": out, "metadata": meta, "nbformat": 4, "nbformat_minor": minor}, indent=1, sort_keys=True, ensure_ascii=False) + "\n"


def notebooks(proj):
    wave = lambda x, y: (66, 133, 244, 255) if abs(y - 100 - 70 * math.sin(x / 40)) < 2.5 else (90, 90, 90, 255) if x in (20, 21) or y in (180, 181) else (0, 0, 0, 0)
    plot = base64.b64encode(png_bytes(400, 200, wave)).decode()
    os.makedirs(proj + "/nb")
    # A second each of red, green and blue
    film = pathlib.Path(__file__).with_name("data").joinpath("colours.mp4").read_bytes()
    pathlib.Path(proj, "nb/colours.mp4").write_bytes(film)
    film = base64.b64encode(film).decode()
    html = lambda text, plain="<IPython.core.display.HTML object>": {"data": {"text/html": text.splitlines(True), "text/plain": plain.splitlines(True)}, "execution_count": 1, "metadata": {}, "output_type": "execute_result"}
    files = {
        "report": [("markdown", INTRO), ("code", "import os\nimport sys", 1), ("code", "for i in range(60):\n    print('line', i)", 2, [{"name": "stdout", "output_type": "stream", "text": [f"line {i}\n" for i in range(60)]}]),
                   ("code", "plot(waves)", 3, [{"data": {"image/png": plot, "text/plain": ["<Figure size 400x200 with 1 Axes>"]}, "metadata": {}, "output_type": "display_data"}]),
                   ("code", "1 / 0", 4, [{"ename": "ZeroDivisionError", "evalue": "division by zero", "output_type": "error", "traceback": ["\x1b[31m" + "-" * 60 + "\x1b[39m", "\x1b[31mZeroDivisionError\x1b[39m                Traceback (most recent call last)", "\x1b[36mCell\x1b[39m\x1b[36m \x1b[39m\x1b[32mIn[4]\x1b[39m\x1b[32m, line 1\x1b[39m\n\x1b[32m----> \x1b[39m\x1b[32m1\x1b[39m \x1b[32;43m1\x1b[39;49m / 0", "\x1b[31mZeroDivisionError\x1b[39m: division by zero"]}]),
                   ("markdown", "## The end\nNothing *more*."), ("raw", "raw text")],
        "maths": [("markdown", "$$\n\\newcommand{\\vect}[1]{\\mathbf{#1}}\n$$"), ("markdown", MATHS), ("code", "solve(x)", 1, [{"data": {"text/latex": ["$\\displaystyle \\frac{\\sqrt{2}}{2}$"], "text/plain": ["sqrt(2)/2"]}, "execution_count": 1, "metadata": {}, "output_type": "execute_result"}])],
        "later": [("code", "\n".join(f"x{i} = {i}" for i in range(120)), 1), ("code", "plot(waves)", 2, [{"data": {"image/png": plot, "text/plain": ["<Figure size 400x200 with 1 Axes>"]}, "metadata": {}, "output_type": "display_data"}])],
        "film": [("code", "show_video()", 1, [html('<video width="320" height="240" controls autoplay loop>\n  <source type="video/mp4" src="data:video/mp4;base64,' + film + '">\n  Your browser does not support the video tag.\n</video>')])],
        "filmfile": [("code", "Video('colours.mp4')", 1, [html('<video src="colours.mp4" controls>\n Your browser does not support the <code>video</code> element.\n</video>')]),
                     ("code", "broken", 2, [html('<video controls><source type="video/mp4" src="data:video/mp4;base64,QUJDREVGRw=="></video>')])],
        "page": [("code", "HTML(chart)", 1, [html('<div id="c">Loading\u2026</div><script>draw("c")</script>')]), ("code", "table", 2, [html("<style>td { x }</style><table><tr><td>1</td></tr></table>", "   a\n0  1")]),
                 ("code", "far", 3, [html('<video src="https://example.com/film.mp4" controls></video>')])],
        "small": [("markdown", "# Title\ntext"), ("code", "x = 20\nprint('hi')", 7), ("code", "x + 1"), ("code", "import json\nundefined_name\nx")],
    }
    for name, cells in files.items():
        with open(f"{proj}/nb/{name}.ipynb", "w", encoding="utf-8", newline="\n") as h:
            h.write(notebook(cells))


def run(nib, name, shots):
    file, extra, steps = S[name]
    if CTRL:
        steps = for_ctrl(name, steps)
    elif SLOW:
        steps = [patient(s) if s[0] == "until" else s for s in steps]
    d = os.path.realpath(tempfile.mkdtemp(prefix="nib-ui-"))
    try:
        proj = os.path.join(d, "demo")
        for f, text in FILES.items():
            os.makedirs(os.path.dirname(os.path.join(proj, f)), exist_ok=True)
            with open(os.path.join(proj, f), "w", encoding="utf-8", newline="\n") as h:
                h.write(text)
        if name == "terminalmouse":
            with open(proj + "/mouse.py", "w") as h:
                h.write(MOUSE)
        if name == "terminalmarked":
            with open(proj + "/links.py", "w", encoding="utf-8") as h:
                h.write(LINKS)
        if name.startswith("notebook") or name in ("zoomleft", "sshrun"):
            notebooks(proj)
            with open(proj + "/nb/maths.md", "w", encoding="utf-8", newline="\n") as h:
                h.write("\\newcommand{\\vect}[1]{\\mathbf{#1}}\n\n" + MATHS)
            os.makedirs(d + "/cfg", exist_ok=True)
            with open(d + "/cfg/settings.json", "w") as h:
                json.dump({"notebook.python": sys.executable.replace("\\", "/")}, h)
        git = ["git", "-c", "user.name=t", "-c", "user.email=t@example.com", "-C", proj]
        subprocess.run(git + ["init", "-q", "-b", "main"], check=True)
        for k, v in (("gc.auto", "0"), ("maintenance.auto", "false")):  # nothing in the background while the folder is copied or removed
            subprocess.run(git + ["config", k, v], check=True)
        subprocess.run(git + ["config", "core.autocrlf", "false"], check=True)
        subprocess.run(git + ["add", "-A"], check=True)
        subprocess.run(git + ["commit", "-qm", "init"], check=True)
        if name.startswith("git"):
            # An older commit by someone else, then changes that are not committed.
            subprocess.run(git + ["commit", "-q", "--amend", "--no-edit", "--author=Ada Lovelace <ada@example.com>", "--date=2024-03-01T10:00:00"], check=True)
            path = os.path.join(proj, M)
            with open(path) as h:
                text = h.read()
            with open(path, "w", newline="\n") as h:
                h.write(text.replace("value * 2", "2 * value").replace("    return 0;\n", "    // Report success\n    return 0;\n"))
            subprocess.run(git + ["commit", "-qam", "Double from the left\n\nReads better next to the formula.", "--author=Grace Hopper <grace@example.com>"], check=True)
            with open(path) as h:
                text = h.read()
            with open(path, "w", newline="\n") as h:
                h.write(text.replace("    Mesh m;\n", "    Mesh mesh;\n    Mesh other;\n").replace("int main() {", "int main(int argc, char** argv) {").replace("#include <cstdio>\n", ""))
            os.remove(os.path.join(proj, "README.md"))
            for k, v in (("user.name", "Eve"), ("user.email", "eve@example.com"), ("commit.gpgsign", "false")):
                subprocess.run(git + ["config", k, v], check=True)
        if name == "gitbranch":
            # Two branches that change the same line
            subprocess.run(git + ["checkout", "-q", "--", "."], check=True)
            with open(path) as h:
                text = h.read()
            for branch, value in (("other", "value * 3"), ("main", "value * 2")):
                if branch == "other":
                    subprocess.run(git + ["switch", "-qc", branch], check=True)
                else:
                    subprocess.run(git + ["switch", "-q", branch], check=True)
                with open(path, "w", newline="\n") as h:
                    h.write(text.replace("2 * value", value))
                subprocess.run(git + ["commit", "-qam", "Use " + value], check=True)
        if name.startswith(("gitgraph", "gitrebase")):
            # A branch that was merged, one that was not, a tag, a stash and a remote that is one commit behind
            clock = [0]
            def commit(file, line, message):
                clock[0] += 60  # a minute apart, so that their order is certain
                date = "@%d +0000" % (1750000000 + clock[0])
                with open(os.path.join(proj, file), "a", newline="\n") as h:
                    h.write(line + "\n")
                subprocess.run(git + ["add", "-A"], check=True)
                subprocess.run(git + ["commit", "-qm", message], check=True, env=dict(os.environ, GIT_AUTHOR_DATE=date, GIT_COMMITTER_DATE=date))
            for args in (["checkout", "-q", "--", "."], ["tag", "v1", "HEAD~1"], ["switch", "-qc", "done"]):
                subprocess.run(git + args, check=True)
            commit("done.txt", "one", "Finished work")
            subprocess.run(git + ["switch", "-qc", "feature", "main"], check=True)
            commit("side.txt", "one", "Feature work")
            commit("side.txt" if name.startswith("gitgraph") else "main.txt", "two" if name.startswith("gitgraph") else "three", "More feature work")
            subprocess.run(git + ["switch", "-q", "main"], check=True)
            commit("main.txt", "one", "Work on main")
            subprocess.run(["git", "init", "-q", "--bare", d + "/remote"], check=True)
            for args in (["merge", "-q", "--no-edit", "--no-ff", "done"], ["remote", "add", "origin", d + "/remote"], ["push", "-q", "-u", "origin", "main"]):
                subprocess.run(git + args, check=True)
            commit("main.txt", "two", "Newest on main")
            with open(proj + "/main.txt", "a") as h:
                h.write("put away\n")
            subprocess.run(git + ["stash", "push", "-q"], check=True)
        if name.startswith("gitmerge"):
            # Two conflicts, and one change on each side that git merges by itself
            subprocess.run(git + ["checkout", "-q", "--", "."], check=True)
            with open(path) as h:
                text = h.read()
            for branch, value, more in (("other", "value * 3", ("    // Report success\n", "    // Report how it went\n")), ("main", "value * 2", ("    // Report success\n", "    // Say that all is well\n"))):
                subprocess.run(git + (["switch", "-qc", branch] if branch == "other" else ["switch", "-q", branch]), check=True)
                with open(path, "w", newline="\n") as h:
                    h.write(("// Made on " + branch + "\n" if branch == "main" else "") + text.replace("2 * value", value).replace(*more) + ("// The end\n" if branch == "other" else ""))
                subprocess.run(git + ["commit", "-qam", "Use " + value], check=True)
        if name == "vim":
            os.makedirs(d + "/cfg")
            with open(d + "/cfg/settings.json", "w") as h:
                h.write('{ "vim.enabled": true }')
        if name == "debugger":
            os.makedirs(d + "/cfg")
            with open(d + "/cfg/settings.json", "w") as h:
                json.dump({"debug.pythonAdapter": [sys.executable.replace("\\", "/"), os.path.join(os.path.dirname(os.path.abspath(__file__)), "debug_adapter.py").replace("\\", "/")]}, h)
        if name == "preview":
            os.makedirs(proj + "/notes", exist_ok=True)
            with open(proj + "/notes/guide.md", "w", encoding="utf-8", newline="\n") as h:
                h.write(MATHS + "\n" + INTRO + "\n## More\n" + "\n\n".join("Paragraph %d with *some* text." % i for i in range(40)) + "\n\n## The end\nDone.\n")
        if name == "testpanel":
            os.makedirs(d + "/cfg")
            with open(d + "/cfg/settings.json", "w") as h:
                h.write('{ "testing.buildFirst": false, "testing.python": "unittest" }')
        if name in ("testpanel", "sshrun"):
            os.makedirs(proj + "/checks")
            os.makedirs(proj + "/out")
            with open(proj + "/checks/test_sums.py", "w", newline="\n") as h:
                h.write(SUMS)
            with open(proj + "/out/CMakeCache.txt", "w", newline="\n") as h:
                h.write("\n")
            with open(proj + "/out/CTestTestfile.cmake", "w", newline="\n") as h:
                h.write('add_test([=[math]=] "%s" "-c" "print(1)")\nadd_test([=[broken]=] "%s" "-c" "import sys; print(\'src/main.cpp:5: error: wrong\'); sys.exit(1)")\n' % ((sys.executable.replace("\\", "/"),) * 2))
        if name.startswith("picture"):
            pictures(proj)
        if name == "plugins":
            with open(proj + "/notes/todo.py", "w", newline="\n") as h:
                h.write("# TODO first\nTODO = 'TODO not here'\n\n# see FIXME second\n")
            with open(proj + "/.editorconfig", "w", newline="\n") as h:
                h.write("root = true\n[*.py]\nindent_style = space\nindent_size = 3\ntrim_trailing_whitespace = true\ninsert_final_newline = true\n")
        if name == "guests":
            here = os.path.dirname(os.path.abspath(__file__))
            os.makedirs(d + "/cfg/plugins/tester")
            os.makedirs(d + "/cfg/plugins/wrong")
            shutil.copy(here + "/guest/guest.wasm", d + "/cfg/plugins/tester/guest.wasm")
            ids = ["read", "change", "hang", "outside", "crooked", "flood", "memory", "trap"]
            with open(d + "/cfg/plugins/tester/plugin.json", "w") as h:
                json.dump({"name": "guest", "title": "Tester", "description": "For tests", "api": 1, "code": "guest.wasm", "start": ["file"], "commands": [{"id": "guest." + i, "title": "Guest " + i} for i in ids],
                           "keybindings": [{"key": "alt+cmd+g", "windows": "ctrl+alt+g", "command": "guest.read"}], "settings": {"guest.size": 5}, "permissions": {"files": "read", "edit": True}}, h)
            with open(d + "/cfg/plugins/wrong/plugin.json", "w") as h:
                h.write('{"name": "todo", "api": 1, "code": "x.wasm"}')
        if name == "filekeys":
            os.makedirs(d + "/cfg")
            with open(d + "/cfg/keybindings.json", "w") as h:
                h.write('[{"key": "enter", "command": "renameFile", "when": "filesExplorerFocus"}]')
        if name == "noserver":
            os.makedirs(d + "/cfg")
            with open(d + "/cfg/settings.json", "w") as h:
                h.write('{"languages": {"python": {"servers": [["no-such-server"]]}}}')
        if name == "slash":
            os.makedirs(os.path.join(proj, "sub dir"))
            open(os.path.join(proj, "sub dir", "it's.py"), "w").close()
            os.makedirs(d + "/cfg")
            with open(d + "/cfg/settings.json", "w") as h:
                json.dump({"commands": {"make": {"python": "echo made-its-${lineNumber}", "*.txt": "echo made-text-${fileBasename}"}, "top": ">cursorTop", "hold": "${python} -c \"input('hold' + 'ing')\""}}, h)
        if name == "slashflags":
            os.makedirs(d + "/cfg")
            with open(d + "/cfg/settings.json", "w") as h:
                json.dump({"commands": {"echo": {"python": {"run": "${python} tools/echo.py ${file}", "flags": {"--fix": "Repair", "--fast": "", "--only=": "One rule"}}}}}, h)
            os.makedirs(proj + "/tools", exist_ok=True)
            with open(proj + "/tools/echo.py", "w") as h:
                h.write("import sys\nprint('got', sys.argv[2:])\nif '--write' in sys.argv: open(sys.argv[1], 'w').write('written = 1\\n')\n")
        if name in ("assist", "snippets"):
            with open(proj + "/src/try.cpp", "w", newline="\n") as h:
                h.write("// Try it\n  area\n  arena\n  volume\n")
        if name in ("slowserver", "slowerserver", "assist", "snippets"):
            os.makedirs(d + "/cfg")
            with open(d + "/cfg/settings.json", "w") as h:
                json.dump({"languages": {"cpp": {"servers": [[sys.executable.replace("\\", "/"), os.path.join(os.path.dirname(os.path.abspath(__file__)), "slow_server.py" if name.startswith("slow") else "assist_server.py").replace("\\", "/")] + (["66"] if name == "slowerserver" else [])]}}}, h)
        if name == "gitscm":
            subprocess.run(["git", "init", "-q", "--bare", d + "/remote.git"], check=True)
            subprocess.run(git + ["remote", "add", "origin", d + "/remote.git"], check=True)
            subprocess.run(git + ["push", "-q", "-u", "origin", "main"], check=True)
        if name == "treescroll":
            for i in range(60):
                open(os.path.join(proj, f"zz{i:02}.txt"), "w").close()
        if name == "searchlate":
            os.makedirs(d + "/slow")
            if not WINDOWS:  # the list of files is late, and already old by then
                with open(d + "/slow/git", "w") as h:
                    h.write(f"""#!/bin/sh\n'{shutil.which("git")}' "$@"\ncode=$?\ncase "$*" in *ls-files*) sleep 0.7;; esac\nexit $code\n""")
                os.chmod(d + "/slow/git", 0o755)
        if name == "sshlang":
            with open(proj + "/tools/try.py", "w", newline="\n") as h:
                h.write("import os\n\n\ndef twice(v): return v * 2\nx: int = 'a'\nprint(  twice(x) )\n")
        if name == "boxfails":
            os.makedirs(proj + "/.devcontainer")
            for n, text in (("devcontainer.json", json.dumps({"build": {"dockerfile": "Dockerfile"}, "workspaceFolder": d.replace("\\", "/") + "/far/demo"})), ("Dockerfile", "FROM broken\n")):
                with open(f"{proj}/.devcontainer/{n}", "w") as h:
                    h.write(text)
        if name in ("boxreal", "boxcompose"):
            os.makedirs(proj + "/.devcontainer")
            j = {"build": {"dockerfile": "Dockerfile"}} if name == "boxreal" else {"dockerComposeFile": "compose.yml", "service": "app", "workspaceFolder": "/work", "overrideCommand": True}
            for n, text in (("devcontainer.json", json.dumps({**j, "postCreateCommand": "cat /built > made.txt; uname >> made.txt"})),
                            ("Dockerfile", f"FROM {os.environ['NIB_DOCKER_IMAGE']}\nUSER root\nRUN echo built > /built\n"),
                            ("compose.yml", "services:\n  app:\n    build: {context: ., dockerfile: Dockerfile}\n    volumes: ['..:/work']\n")):
                with open(f"{proj}/.devcontainer/{n}", "w") as h:
                    h.write(text)
        if name in ("boxproject", "boxterminal"):
            os.makedirs(proj + "/.devcontainer")
            with open(proj + "/.devcontainer/devcontainer.json", "w") as h:
                json.dump({"name": "Demo", "image": "made", "workspaceFolder": d.replace("\\", "/") + "/far/demo", "postCreateCommand": "echo once for $BOX_USER >> made.txt", "postStartCommand": "echo started $MORE >> made.txt"}, h)
        if name.startswith(("ssh", "box")):
            shutil.copytree(proj, d + "/far/demo", symlinks=True, ignore=shutil.ignore_patterns("*.lock"))
            for k, v in (("user.name", "t"), ("user.email", "t@example.com")):
                subprocess.run(["git", "-C", d + "/far/demo", "config", k, v], check=True)
            os.makedirs(d + "/cfg", exist_ok=True)
            with open(d + "/cfg/settings.json", "w") as h:
                json.dump({"testing.buildFirst": False, "testing.python": "unittest", "debug.pythonAdapter": [sys.executable.replace("\\", "/"), os.path.join(os.path.dirname(os.path.abspath(__file__)), "debug_adapter.py").replace("\\", "/")], "containers.program": sys.executable.replace("\\", "/"), "containers.arguments": [os.path.join(os.path.dirname(os.path.abspath(__file__)), "fake_docker.py").replace("\\", "/")], "ssh.program": sys.executable.replace("\\", "/"), "ssh.arguments": [os.path.join(os.path.dirname(os.path.abspath(__file__)), "fake_ssh.py").replace("\\", "/")]}, h)
        def prepare(steps):
            real = []
            for s in steps:
                if s[0] == "shot":
                    if not shots:
                        continue
                    s = ["shot", os.path.join(shots, s[1] + ".png").replace("\\", "/")]
                if s[0] == "write":
                    s = ["write", os.path.join(proj, s[1]).replace("\\", "/"), s[2]]
                if s[0] == "far":
                    s = ["write", os.path.normpath(os.path.join(d, "far", "demo", s[1])).replace("\\", "/"), s[2]]
                if s[0] == "files":
                    s = ["files", os.path.join(proj, s[1]).replace("\\", "/"), *s[2:]]
                if s[0] == "open":
                    s = ["open", os.path.join(proj, s[1]).replace("\\", "/")]
                real.append(s)
            return real

        script = os.path.join(d, "s.json")
        with open(script, "w") as h:
            json.dump(prepare(steps), h)
        args = [nib, "--script", script, "--config", d + "/cfg", "--state", d + "/state"] + (extra or ["--dark"]) + ([] if name in ("loose", "sshstart") else [proj]) + [file if name == "sshstart" else os.path.join(proj, file)]
        env = {k: v for k, v in os.environ.items() if k != "XDG_CONFIG_HOME"}
        env["XDG_DATA_HOME"] = d + "/data"  # with the trash can of Linux
        if not WINDOWS:  # a short prompt, whatever the computer is called
            env["ZDOTDIR"] = d + "/shell"
            os.makedirs(d + "/shell")
            for rc, more in ((".zprofile", ""), (".zshrc", "PS1='%1~ %% '\n")):
                with open(f"{d}/shell/{rc}", "w") as h:
                    h.write(f"[ -f ~/{rc} ] && . ~/{rc}\n{more}")
        if name == "searchlate":
            env["PATH"] = d + "/slow" + os.pathsep + env["PATH"]
        if name in ("boxreal", "boxcompose"):
            os.makedirs(d + "/cfg", exist_ok=True)
            with open(d + "/cfg/settings.json", "w") as h:
                h.write("{}")
        if name.startswith(("ssh", "box")):
            env["NIB_FAKE_HOME"] = d + "/far"
        if name.startswith("notebook") or name == "sshrun":
            env["PYTHONPATH"] = os.path.join(os.path.dirname(os.path.abspath(__file__)), "jupyter")
        began = time.time()
        r = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=150 if SLOW else 55, env=env, stdin=subprocess.DEVNULL)
        if name in AGAIN and r.returncode == 0:
            # Started once more without files, as from the Dock.
            with open(script, "w") as h:
                json.dump(prepare(for_ctrl(name, AGAIN[name]) if CTRL else AGAIN[name]), h)
            r = subprocess.run(args[:-2], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60 if SLOW else 30, env=env, stdin=subprocess.DEVNULL)
        first = "".join(l + "\n" for l in r.stdout.splitlines() if l.startswith(("TIMEOUT", "step ")))[:1500]  # the end alone does not say how it began
        return r.returncode == 0 and "script ok" in r.stdout, f"exit code {r.returncode:#x}\n{first}----\n" + (r.stdout + r.stderr)[-int(os.environ.get("NIB_TAIL", 3500)):], time.time() - began
    except subprocess.TimeoutExpired as e:
        return False, "timed out\n" + str(e.stdout)[-1500:], 55
    finally:
        if name in ("boxreal", "boxcompose"):  # only what belongs to this folder
            mine = subprocess.run(["docker", "ps", "-a", "--filter", f"label=dev.nib.folder={proj}", "--format", "{{.Names}}"], capture_output=True, text=True).stdout.split()
            for n in mine:
                subprocess.run(["docker", "rm", "-f", n], capture_output=True)
                subprocess.run(["docker", "network", "rm", n + "_default"], capture_output=True)
                subprocess.run(["docker", "rmi", n, n + "-app"], capture_output=True)
        shutil.rmtree(d, ignore_errors=True)


def main():
    a = sys.argv[1:]
    nib, shots = a.pop(0), None
    if a and a[0] == "--shots":
        shots = os.path.abspath(a[1])
        os.makedirs(shots, exist_ok=True)
        a = a[2:]
    part, parts = 1, 1
    if a and a[0] == "--part":  # e.g. 2/3
        part, parts = map(int, a[1].split("/"))
        a = a[2:]
    repeat = 1
    if a and a[0] == "--repeat":  # to catch what goes wrong only now and then
        repeat = int(a[1])
        a = a[2:]
    names = a or [n for n in S if not CTRL or n not in MAC_ONLY]
    for n in [] if WINDOWS else [n for n in names if n in NEEDS and not shutil.which(NEEDS[n])]:
        print(f"skip  {n}: {NEEDS[n]} is not installed")
        names.remove(n)
    helpers = [os.path.join(os.path.dirname(nib), p) for p in ("../Resources/helpers", "resources/helpers")]
    if not any(map(os.path.isdir, helpers)):  # built without -DNIB_HELPERS=ON
        names = [n for n in names if not n.startswith(("ssh", "box"))]
    if "NIB_DOCKER_IMAGE" not in os.environ:
        names = [n for n in names if n not in ("boxreal", "boxcompose")]
    names = names[part - 1::parts] * repeat
    if WINDOWS:
        sys.stdout.reconfigure(encoding="utf-8")
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for name, (ok, out, took) in zip(names, pool.map(lambda n: run(nib, n, shots), names)):
            print(("ok    " if ok else "FAIL  ") + f"{name:10} {took:5.1f} s")
            if not ok or name in os.environ.get("NIB_VERBOSE", "").split(","):
                bad += not ok
                print(out)
    sys.exit(1 if bad else 0)


main()

#!/usr/bin/env python3
"""Drives the real app without a window. Every scenario gets its own project, settings and process.

Usage: ui_tests.py path/to/Nib [--shots DIR] [--part 1/3] [--repeat 20] [scenario...]
"""
import base64, concurrent.futures, json, math, os, shutil, struct, subprocess, sys, tempfile, time, zlib

WINDOWS = os.name == "nt"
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
    "slowserver": (M, [], [
        ["key", "ctrl+g"], ["text", "9"], ["key", "enter"], ["key", "cmd+enter"], ["text", "m."], ["until", "\"sides", 5000], ["key", "tab"], ["until", "m.sides", 500]]),
    "navigate": (M, [], [
        ["until", "\"branch\": \"main\"", 5000], ["key", "ctrl+g"], ["text", "10:15"], ["key", "enter"], ["key", "f12"], ["until", "\"line\": 4", 9000], ["key", "ctrl+-"], ["expect", "line", 10],
        ["key", "cmd+k"], ["key", "cmd+i"], ["until", "int twice", 9000], ["wait", 200], ["shot", "hover"], ["key", "escape"], ["key", "shift+f12"], ["until", "\"prompt\": \"3 references", 4000] , ["key", "escape"],
        ["key", "f2"], ["text", "dbl"], ["key", "enter"], ["until", "dbl(21)", 9000], ["until", "3 changes in 1 file", 1000], ["key", "cmd+z"], ["until", "twice(21)", 1000]]),
    "notebookview": ("nb/report.ipynb", [], [
        ["expect", "mode", "cells"], ["expect", "cell", 1], ["wait", 900], ["shot", "notebook-1"], ["expect", "dirty", False], ["scroll", 0, 700], ["wait", 500], ["shot", "notebook-2"], ["scroll", 0, 700], ["wait", 400], ["shot", "notebook-3"],
        ["dark", 0], ["scroll", 0, -3000], ["wait", 200], ["shot", "notebook-4"], ["key", "enter"], ["expect", "mode", "text"], ["wait", 300], ["shot", "notebook-5"], ["key", "escape"], ["expect", "mode", "cells"], ["expect", "dirty", False]]),
    # Formulas are typeset, in the text and on their own; what LaTeX does not know stays as it is written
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
        ["until", "\"branch\": \"main\"", 5000], ["key", "cmd+down"], ["key", "enter"], ["text", "def f(a,b): return (a+b)\n"], ["key", "shift+alt+f"], ["until", "def f(a, b):\\n    return a + b", 9000], ["until", "c7 x = 20\\nprint(\\\"hi\\\")", 100], ["wait", 200], ["shot", "notebook-format"],
        ["key", "cmd+s"], ["until", "\"dirty\": false", 2000], ["key", "ctrl+shift+g"], ["wait", 900], ["shot", "notebook-scm"], ["key", "ctrl+shift+g"], ["key", "cmd+1"], ["key", "cmd+z"], ["until", "import json\\nundefined_name\\nx\"", 500]]),
    "notebookmouse": ("nb/small.ipynb", [], [
        # Run by the button, edit with a click, add with a button, then drag over the text
        ["wait", 300], ["click", 200, 415], ["expect", "cell", 5], ["expect", "mode", "text"], ["text", "added"], ["wait", 100], ["click", 200, 132], ["expect", "cell", 1], ["expect", "mode", "cells"], ["wait", 100], ["click", 118, 201], ["until", "=> hi", 20000], ["expect", "cell", 2],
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
        ["move", 900, 60], ["wait", 50], ["move", 905, 64], ["until", "\"card\": \"Ada Lovelace: init", 3000], ["wait", 250], ["shot", "git-blank"], ["move", 500, 600], ["wait", 40], ["move", 905, 114], ["until", "\"card\": \"Grace Hopper: Double from the left\\n\\nReads better", 3000], ["wait", 250], ["shot", "git-hover"],
        ["click", 1016, 234], ["until", "History of main.cpp", 3000], ["key", "escape"], ["expect", "card", ""], ["click", 160, 197], ["until", "\"card\": \"not committed|int main() {", 1000], ["key", "escape"], ["expect", "card", ""], ["expect", "line", 4], ["key", "cmd+k"], ["key", "cmd+g"], ["until", "\"view\": \"TMMMMMMF", 3000], ["wait", 300], ["shot", "git-commit"], ["expect", "tabs", 2],
        ["text", "x"], ["until", "only shows changes", 500], ["expect", "tabs", 2], ["key", "cmd+x"], ["key", "backspace"], ["expect", "dirty", False], ["key", "cmd+s"], ["key", "enter"], ["expect", "file", "main.cpp"],
        ["key", "cmd+k"], ["key", "cmd+d"], ["until", "main.cpp (changes)", 3000], ["until", "\"view\": \"F ", 100], ["wait", 300], ["shot", "git-diff"], ["key", "alt+f5"], ["key", "ctrl+tab"], ["wait", 200],
        ["key", "cmd+w"], ["wait", 100], ["key", "cmd+k"], ["key", "cmd+h"], ["until", "History of main.cpp", 3000], ["expect", "palette", ["Double from the left", "init"]], ["wait", 200], ["shot", "git-history"], ["key", "down"], ["key", "enter"], ["until", "\"view\": \"TMMMMF", 3000], ["key", "cmd+w"],
        ["run", "git.changedFiles"], ["until", "Changes since the last commit", 3000], ["expect", "palette", ["All changes", "README.md", "main.cpp"]], ["wait", 200], ["shot", "git-files"], ["text", "readme"], ["key", "enter"], ["until", "README.md (changes)", 3000], ["until", "\"view\": \"F---", 100], ["key", "enter"], ["until", "no longer exists", 500], ["key", "cmd+w"],
        ["run", "git.changedFiles"], ["until", "Changes since the last commit", 3000], ["key", "enter"], ["until", "All changes", 3000], ["wait", 200], ["shot", "git-all"]]),
    "gitscm": (M, [], [
        ["key", "ctrl+shift+g"], ["expect", "focus", "scmtext"], ["expect", "sidebar", "changes"], ["until", "\"open\": \"D README.md, M src/main.cpp\"", 5000], ["wait", 400], ["shot", "scm"],
        ["key", "cmd+enter"], ["until", "Write a message", 500], ["key", "down"], ["expect", "focus", "scm"], ["key", "down"], ["key", "down"], ["key", "space"], ["until", "\"staged\": \"M src/main.cpp\"", 4000], ["expect", "open", "D README.md"],
        ["write", M, "// both\n"], ["until", "\"open\": \"D README.md, M src/main.cpp\"", 6000], ["move", 120, 193], ["wait", 200], ["shot", "scm-staged"],
        ["click", 60, 193], ["until", "main.cpp (staged)", 3000], ["wait", 200], ["shot", "scm-staged-page"], ["expect", "tabs", 2],
        ["click", 60, 271], ["until", "main.cpp (not staged)", 3000], ["wait", 200], ["expect", "tabs", 3], ["shot", "scm-open-page"],
        ["answer", 1], ["key", "cmd+w"], ["key", "cmd+w"], ["click", 60, 271], ["until", "main.cpp (not staged)", 3000], ["key", "ctrl+shift+g"], ["key", "tab"], ["key", "cmd+backspace"], ["wait", 300], ["expect", "open", "D README.md, M src/main.cpp"],
        ["answer", 0], ["key", "cmd+backspace"], ["until", "\"open\": \"D README.md\"", 4000], ["until", "No changes since", 3000], ["key", "cmd+w"], ["until", "Mesh other", 3000],
        ["run", "git.unstageAll"], ["until", "\"staged\": \"\"", 4000], ["expect", "open", "D README.md, M src/main.cpp"], ["run", "git.stage"], ["until", "\"staged\": \"M src/main.cpp\"", 4000],
        ["click", 60, 94], ["text", "Use a second mesh"], ["shot", "scm-message"], ["key", "cmd+enter"], ["until", "\"staged\": \"\"", 5000], ["until", "\"sync\": \"1/0 origin/main\"", 4000], ["until", "\"message\": \"\"", 5000], ["expect", "open", "D README.md"], ["wait", 200], ["shot", "scm-push"],
        ["click", 100, 170], ["until", "\"sync\": \"0/0 origin/main\"", 6000],
        ["write", "new.txt", "n\n"], ["until", "D README.md, ? new.txt", 6000], ["choose", "Discard Changes\u2026"], ["click", 60, 193, "right"], ["until", "\"open\": \"? new.txt\"", 4000],
        ["key", "ctrl+shift+g"], ["expect", "focus", "editor"], ["key", "ctrl+shift+g"], ["expect", "focus", "scmtext"], ["text", "Add a note"], ["click", 100, 130], ["until", "\"open\": \"\"", 5000], ["until", "1/0 origin/main", 4000],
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
    "gittree": (M, ["--light"], [["key", "cmd+b"], ["write", "notes/fresh.txt", "x"], ["until", "? notes/fresh.txt", 6000], ["wait", 300], ["shot", "git-tree"], ["key", "ctrl+shift+g"], ["wait", 300], ["shot", "scm-light"]]),
    "treescroll": (M, [], [["run", "workbench.view.explorer"], ["wait", 300]] + [["key", "down"]] * 50 + [["wait", 100], ["until", "\"treeTop\": \"7", 500], ["shot", "treescroll"]]),
    "gitrevert": (M, ["--light"], [
        ["until", "\"branch\": \"main\"", 5000], ["wait", 500], ["key", "cmd+k"], ["key", "cmd+d"], ["until", "main.cpp (changes)", 3000], ["wait", 300], ["shot", "git-light"], ["key", "ctrl+tab"], ["expect", "file", "main.cpp"],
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
    "themes": (M, [], [["key", "ctrl+g"], ["text", "10:15"], ["key", "enter"], ["until", "\"branch\": \"main\"", 5000], ["key", "cmd+b"], ["key", "cmd+enter"], ["text", "int n = \"x\"; // note"], ["key", "ctrl+`"], ["until", "annot initialize", 9000], ["wait", 500], ["text", "ls"], ["key", "enter"], ["key", "cmd+1"],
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
}

# Steps for a second start of the same scenario.
AGAIN = {"terminalfolder": [["wait", 300], ["expect", "grid", "*main.cpp | *terminal"], ["expect", "focus", "terminal"], ["wait", 700], ["text", "echo $((2+3))-again"], ["key", "enter"], ["until", "5-again", 8000]], "terminalmove": [["key", "ctrl+`"], ["wait", 500], ["expect", "terminals", "1 bottom 288"], ["drag", 40, 478, 1100, 200], ["wait", 400], ["expect", "terminals", "1 right 524"]], "folders": [["wait", 300], ["expect", "grid", "*main.cpp | main.cpp,*a.txt"], ["open", "tools"], ["expect", "grid", "*steps.py"], ["open", "../demo"], ["expect", "grid", "*main.cpp | main.cpp,*a.txt"]], "picturesvg": [["until", "Q40 0 60", 500], ["expect", "panes", 2], ["key", "cmd+2"], ["until", "120 \u00d7 80", 3000]], "gridsession": [["wait", 300], ["expect", "grid", "*main.cpp / (main.cpp,*mesh.h | *shape.h)"], ["expect", "file", "mesh.h"], ["expect", "line", 3]]}


# ---- Windows: the scenarios are written with the Mac's shortcuts.
KEYS = {"cmd+up": "ctrl+home", "cmd+down": "ctrl+end", "cmd+backspace": "delete", "ctrl+-": "alt+left", "ctrl+shift+-": "alt+right", "alt+cmd+f": "ctrl+h", "alt+cmd+c": "alt+c", "ctrl+cmd+left": "ctrl+alt+left"}
# Need programs or a sandbox that are not there.
MAC_ONLY = {"lisp", "latex", "texpreview", "notebookmaths", "notebookmathsmd", "terminalmouse", "terminalmarked"}
# What a scenario cannot do without, where not everything is installed
NEEDS = {"lisp": "sbcl", "latex": "chktex", "texpairs": "digestif", "texpreview": "pdflatex", "notebookmaths": "pdflatex", "notebookmathsmd": "pdflatex"}
# Steps that differ, by scenario: what is there, what takes its place.
INSTEAD = {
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


def patient(s):
    return ["until", s[1], (s[2] if len(s) > 2 else 8000) * 3 + 2000]


def for_windows(name, steps):
    out, chord = [], False
    for s in steps:
        for old, new in INSTEAD.get(name, []):
            if s == old:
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
    if WINDOWS:
        full = proj.replace("/", "\\") + "\\pics\\full."
        make = "Add-Type -AssemblyName System.Drawing; $p = [System.Drawing.Image]::FromFile('" + full + "png');" + "".join(f"$p.Save('{full}{ext}', [System.Drawing.Imaging.ImageFormat]::{kind});" for kind, ext in (("Jpeg", "jpg"), ("Gif", "gif"), ("Tiff", "tiff"), ("Bmp", "bmp")))
        subprocess.run(["powershell", "-NoProfile", "-Command", make], check=True, capture_output=True)
    for kind, ext in () if WINDOWS else (("jpeg", "jpg"), ("gif", "gif"), ("tiff", "tiff"), ("bmp", "bmp"), ("heic", "heic")):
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
    files = {
        "report": [("markdown", INTRO), ("code", "import os\nimport sys", 1), ("code", "for i in range(60):\n    print('line', i)", 2, [{"name": "stdout", "output_type": "stream", "text": [f"line {i}\n" for i in range(60)]}]),
                   ("code", "plot(waves)", 3, [{"data": {"image/png": plot, "text/plain": ["<Figure size 400x200 with 1 Axes>"]}, "metadata": {}, "output_type": "display_data"}]),
                   ("code", "1 / 0", 4, [{"ename": "ZeroDivisionError", "evalue": "division by zero", "output_type": "error", "traceback": ["\x1b[31m" + "-" * 60 + "\x1b[39m", "\x1b[31mZeroDivisionError\x1b[39m                Traceback (most recent call last)", "\x1b[36mCell\x1b[39m\x1b[36m \x1b[39m\x1b[32mIn[4]\x1b[39m\x1b[32m, line 1\x1b[39m\n\x1b[32m----> \x1b[39m\x1b[32m1\x1b[39m \x1b[32;43m1\x1b[39;49m / 0", "\x1b[31mZeroDivisionError\x1b[39m: division by zero"]}]),
                   ("markdown", "## The end\nNothing *more*."), ("raw", "raw text")],
        "maths": [("markdown", "$$\n\\newcommand{\\vect}[1]{\\mathbf{#1}}\n$$"), ("markdown", MATHS), ("code", "solve(x)", 1, [{"data": {"text/latex": ["$\\displaystyle \\frac{\\sqrt{2}}{2}$"], "text/plain": ["sqrt(2)/2"]}, "execution_count": 1, "metadata": {}, "output_type": "execute_result"}])],
        "small": [("markdown", "# Title\ntext"), ("code", "x = 20\nprint('hi')", 7), ("code", "x + 1"), ("code", "import json\nundefined_name\nx")],
    }
    for name, cells in files.items():
        with open(f"{proj}/nb/{name}.ipynb", "w", encoding="utf-8", newline="\n") as h:
            h.write(notebook(cells))


def run(nib, name, shots):
    file, extra, steps = S[name]
    if WINDOWS:
        steps = for_windows(name, steps)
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
        if name.startswith("notebook") or name == "zoomleft":
            notebooks(proj)
            with open(proj + "/nb/maths.md", "w", encoding="utf-8", newline="\n") as h:
                h.write("\\newcommand{\\vect}[1]{\\mathbf{#1}}\n\n" + MATHS)
            os.makedirs(d + "/cfg")
            with open(d + "/cfg/settings.json", "w") as h:
                json.dump({"notebook.python": sys.executable.replace("\\", "/")}, h)
        git = ["git", "-c", "user.name=t", "-c", "user.email=t@example.com", "-C", proj]
        subprocess.run(git + ["init", "-q", "-b", "main"], check=True)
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
        if name.startswith("picture"):
            pictures(proj)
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
        if name == "slowserver":
            os.makedirs(d + "/cfg")
            with open(d + "/cfg/settings.json", "w") as h:
                json.dump({"languages": {"cpp": {"servers": [[sys.executable.replace("\\", "/"), os.path.join(os.path.dirname(os.path.abspath(__file__)), "slow_server.py").replace("\\", "/")]]}}}, h)
        if name == "gitscm":
            subprocess.run(["git", "init", "-q", "--bare", d + "/remote.git"], check=True)
            subprocess.run(git + ["remote", "add", "origin", d + "/remote.git"], check=True)
            subprocess.run(git + ["push", "-q", "-u", "origin", "main"], check=True)
        if name == "treescroll":
            for i in range(60):
                open(os.path.join(proj, f"zz{i:02}.txt"), "w").close()
        def prepare(steps):
            real = []
            for s in steps:
                if s[0] == "shot":
                    if not shots:
                        continue
                    s = ["shot", os.path.join(shots, s[1] + ".png").replace("\\", "/")]
                if s[0] == "write":
                    s = ["write", os.path.join(proj, s[1]).replace("\\", "/"), s[2]]
                if s[0] == "files":
                    s = ["files", os.path.join(proj, s[1]).replace("\\", "/"), *s[2:]]
                if s[0] == "open":
                    s = ["open", os.path.join(proj, s[1]).replace("\\", "/")]
                real.append(s)
            return real

        script = os.path.join(d, "s.json")
        with open(script, "w") as h:
            json.dump(prepare(steps), h)
        args = [nib, "--script", script, "--config", d + "/cfg", "--state", d + "/state"] + (extra or ["--dark"]) + ([] if name == "loose" else [proj]) + [os.path.join(proj, file)]
        env = {k: v for k, v in os.environ.items() if k != "XDG_CONFIG_HOME"}
        if not WINDOWS:  # a short prompt, whatever the computer is called
            env["ZDOTDIR"] = d + "/shell"
            os.makedirs(d + "/shell")
            for rc, more in ((".zprofile", ""), (".zshrc", "PS1='%1~ %% '\n")):
                with open(f"{d}/shell/{rc}", "w") as h:
                    h.write(f"[ -f ~/{rc} ] && . ~/{rc}\n{more}")
        if name.startswith("notebook"):
            env["PYTHONPATH"] = os.path.join(os.path.dirname(os.path.abspath(__file__)), "jupyter")
        began = time.time()
        r = subprocess.run(args, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=150 if SLOW else 55, env=env, stdin=subprocess.DEVNULL)
        if name in AGAIN and r.returncode == 0:
            # Started once more without files, as from the Dock.
            with open(script, "w") as h:
                json.dump(prepare(for_windows(name, AGAIN[name]) if WINDOWS else AGAIN[name]), h)
            r = subprocess.run(args[:-2], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=60 if SLOW else 30, env=env, stdin=subprocess.DEVNULL)
        return r.returncode == 0 and "script ok" in r.stdout, f"exit code {r.returncode:#x}\n" + (r.stdout + r.stderr)[-3500:], time.time() - began
    except subprocess.TimeoutExpired as e:
        return False, "timed out\n" + str(e.stdout)[-1500:], 55
    finally:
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
    names = a or [n for n in S if not WINDOWS or n not in MAC_ONLY]
    for n in [] if WINDOWS else [n for n in names if n in NEEDS and not shutil.which(NEEDS[n])]:
        print(f"skip  {n}: {NEEDS[n]} is not installed")
        names.remove(n)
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

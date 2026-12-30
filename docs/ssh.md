# Working on other computers over SSH

`SSH: Connect to Host…` in the command palette, or *Connect over SSH* on the start page, connects to another computer and opens a folder there. The files, the terminal and your own commands are then those of that computer.

## What it needs

- **On your computer**: `ssh`, which macOS, Windows and nearly every Linux bring along. It is the optional feature *OpenSSH Client* in the settings of Windows, if it is missing. Nib starts it, so your `~/.ssh/config`, keys, agent and jump hosts work as in a terminal.
- **On the other computer**: an SSH server you can log in to. Linux and Windows on x86-64, Linux on ARM, and Macs. No admin rights, no open port, nothing to install by hand.

The list shows the hosts in `~/.ssh/config` and those you used before. Any other can be typed, as `user@host` or `user@host:2222`.

## From a terminal

```
nib ssh me@host:/srv/project
nib ssh host:work/project
nib ssh host:/srv/project/main.cpp:12
nib ssh host
```

A folder that does not start with `/` is in your home folder there. Without one, Nib asks which to open. Ports go behind the host, `me@host:2222:/srv`, and `ssh://me@host:2222/srv` works too. `nib -n ssh …` opens a new window. For a file that is called `ssh`, type `nib ./ssh`.

## What happens

1. Nib starts `ssh`. If it asks for a password, the passphrase of a key, or whether an unknown computer is the right one, the question appears in Nib's window. The answer goes to `ssh` and is not stored.
2. The first time, Nib asks whether it may copy its helper there: one program of less than 1 MB, in `.nib/helper` in your home folder. To remove it, delete that folder.
3. The helper runs as your user, talks to Nib through the SSH connection only, and ends with it.

## What works

| | |
|---|---|
| Files | Tree, opening, saving, new files, renaming, moving, copying, dropping files from your computer, pictures. Changes that others make there show up after a second or two |
| Programs | Terminals, `/run` and your other commands, with the Python of the project over there |
| Project | Going to a file, searching and replacing in files, Git with the marks, the commit graph and the merge editor. The other computer does the searching, so only the results come over the connection |
| Languages | Errors, completion, going to definitions, formatting and quick fixes, with the language servers and linters of the other computer |
| Running | Cells of notebooks, the test panel, and the debugger for C, C++ and Python |

Deleting moves files to the trash of the other computer if it has one, as Linux desktops do. Otherwise Nib asks before it deletes for good.

Terminals open on the computer the folder is on. Those that were open before go on where they are, and their tabs say so.

## Tools

Language servers, `ruff`, `ipykernel`, `pytest`, CMake and `lldb-dap` have to be installed on the other computer, where the project and its packages are. If one is missing, Nib says so, and how to install it there. The Python is that of the project over there, as described in the README.

- A program that your settings name by its full path is used if it is in the same place over there. Otherwise Nib looks for its name.
- Lisp and LaTeX files are checked over there too. If SBCL or `chktex` is missing there, those on your computer do it. As on your computer, Lisp is only checked where its macros can be kept from changing files, which takes Bubblewrap on Linux.
- Previews of LaTeX are made on your computer.
- If Python has no `debugpy` there, Nib asks whether to install it into `.nib/debugpy` in your home folder on that computer.

## When the connection breaks

Nib notices within seconds and says so. Open files stay open, going to a file still shows the last list, and what you type is kept on your computer, also through a crash. Nib tries to connect again by itself, first after a second, then less and less often, down to once a minute. It does so without asking you anything: if the other computer wants a password, Nib stops and waits for `SSH: Connect Again`, which is also behind the name of the computer above the file tree.

Until then nothing is saved over there. Files that changed there in the meantime are read again; where you have unsaved changes, saving asks first. Programs over there end with the connection: those in terminals, what is being debugged, and the kernels of notebooks with their variables. Language servers start again by themselves.

## Older versions of ssh

Before 8.4, `ssh` asked for passwords only in a terminal. With such a version Nib connects if nothing has to be asked: connect once in a terminal, so that the computer is known, and use a key that `ssh-agent` holds. `ssh -V` shows the version.

## Settings

| Setting | Default | |
|---|---|---|
| `ssh.program` | `"ssh"` | Another `ssh` |
| `ssh.arguments` | `[]` | For every connection, for example `["-o", "ServerAliveInterval=30"]` |

Both are only read from your own settings, never from a project.

## Building it

The helpers for all systems are built with [Zig](https://ziglang.org), which brings the libraries of the others along. `cmake -DNIB_HELPERS=ON` downloads it (100 MB) into the build folder. Without it, Nib builds as before but cannot connect. The code is in `src/helper` and `src/core/remote.cpp`; `src/core/wire.h` describes the messages.

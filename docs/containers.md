# Working in containers

A container is to Nib what [another computer](ssh.md) is: its files, terminals, commands, search, Git, language servers, notebooks, tests and debugger. The tools have to be installed in the container, as over SSH.

It takes [Docker](https://www.docker.com) on your computer, and containers with Linux and a shell. For Podman, set `"containers.program": "podman"`; that is not tested. Docker Desktop, OrbStack and Rancher Desktop are found where they install themselves; for another place, `containers.program` takes a full path.

## The container of a project

`Containers: Reopen Folder in Container` reads `.devcontainer/devcontainer.json` or `.devcontainer.json`, the format VS Code and others use too, and

1. shows what the container is made from and which commands run, and asks. It asks again whenever that changes,
2. builds or downloads the image and starts the container, with the folder in it as `/workspaces/<name>`,
3. runs the commands of the project, copies the helper into the container, and opens the folder there.

What you change in the folder is changed on your computer as well, because it is the same folder. The first time takes as long as the image needs; `Containers: Show Log` tells what happened, and `Containers: Cancel Building` stops it.

If the project has no such file, Nib asks for an image and writes one. `Containers: Configure Dev Container` opens it.

| Command | |
|---|---|
| `Containers: Rebuild Container` | After a change of the file, or to begin anew. What was installed by hand in the container is lost |
| `Containers: Reopen Folder on This Computer` | Back, while the container goes on |
| `Containers: Stop Container` | Nib does not stop it by itself, not when it is closed either |
| `Containers: Attach to Container…` | Any other container. One that has stopped is started |

They are also behind the name of the container above the file tree.

## What Nib knows of devcontainer.json

- `name`, `image`, `build` with `dockerfile`, `context`, `target` and `args`
- `dockerComposeFile`, `service`, `runServices`
- `workspaceFolder`, `workspaceMount`, `mounts`, `runArgs`, `init`, `privileged`, `capAdd`, `securityOpt`, `overrideCommand`
- `containerEnv`, `remoteEnv`, `containerUser`, `remoteUser`, also from images that say so themselves
- `forwardPorts` and `appPort`, which only your own computer can reach. A change needs `Rebuild Container`
- `initializeCommand`, which runs on your computer, and `onCreateCommand`, `updateContentCommand`, `postCreateCommand`, `postStartCommand`, `postAttachCommand`
- The variables `${localWorkspaceFolder}`, `${containerWorkspaceFolder}`, both with `Basename`, `${localEnv:NAME}`, `${containerEnv:NAME}` in `remoteEnv`, and `${devcontainerId}`

Nib does not know `features`, the ports of other services, and what stands in `customizations` for other editors. It names the features and ports it leaves out before it starts. Install what a feature would bring in a Dockerfile.

## Good to know

- A container stays, also when the computer is turned off, with everything that was installed in it. The next day, start Docker and open the folder in its container again.
- Terminals that were open before go on on your computer. Their tabs say so, and the panel shows one in the container.
- On Linux, files that programs in the container write belong to the user in there, often `root`. `remoteUser` changes that.
- Folders on another computer cannot be opened in a container there.
- `containers.arguments` goes before every command, for example `["--context", "work"]`. Both settings are only read from your own settings, never from a project.

#pragma once
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include "json.h"

// Development containers: what a project says about its container in devcontainer.json, and the commands of Docker that
// make it so. Nothing here starts anything. The format is that of containers.dev, as far as Nib knows it.
namespace devbox {
struct Config {
    std::string file, folder;                    // devcontainer.json, and the project it belongs to
    std::string name, title;                     // of the container, always the same for a folder. title: what the project calls it
    std::string mark;                            // changes with everything the container is made from
    std::string image, dockerfile, context, target;
    std::vector<std::string> buildArguments;     // NAME=value
    std::vector<std::string> compose, services;  // files, and what to start beside service
    std::string service;
    std::string workspace, workspaceMount;       // where the project is in the container
    std::vector<std::string> mounts, runArguments, ports;
    std::vector<std::string> variables;          // NAME=value, for everything in the container
    std::vector<std::pair<std::string, std::string>> toolVariables;  // for what Nib starts there. Can still hold ${containerEnv:NAME}
    std::string containerUser, user;             // user: for what Nib starts there
    bool idle = true;                            // only waits, in place of the program of the image
    Json initialize, onCreate, updateContent, postCreate, postStart, postAttach;
    std::vector<std::string> ignored;            // what Nib does not know
};
std::vector<std::string> find(const std::string& folder);  // the files, the usual one first
bool read(const std::string& file, const std::string& folder, Config& c, std::string& error);
std::string fresh(const std::string& title, const std::string& image);  // the text of a new file

using Argv = std::vector<std::string>;
// The commands in one of the entries for commands: a text for the shell, a list of arguments, or several with names
std::vector<Argv> commands(const Json& j, bool windows = false);
std::string readable(const Argv& a);

// Arguments for docker
Argv build(const Config& c);
std::string builtImage(const Config& c);  // what run starts
Argv run(const Config& c);
Argv composeUp(const Config& c, const std::string& extra, bool again);  // extra: the file with composeExtra
std::string composeExtra(const Config& c);
Argv inside(const std::string& name, const std::string& user, const std::string& folder, const std::vector<std::string>& variables, const Argv& command);
void fromImage(Config& c, const std::string& metadata);  // what images made for this say about themselves
std::vector<std::string> toolVariables(const Config& c, const Json& environment);  // environment: of the container, as a list
}

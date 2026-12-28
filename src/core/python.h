#pragma once
#include <string>
#include <vector>

// The Python a project is written for, read from its files. Nothing from the project is executed.
struct PythonEnv {
    std::string version;               // "3.12", or empty when the project does not say
    std::string source;                // the file it came from
    std::vector<std::string> packages; // site-packages of the project's virtual environment
    std::string interpreter;           // an installed interpreter of that version, outside the project
    std::string signature() const;
};
std::string pythonRoot(const std::string& file, const std::string& workspace);  // nearest folder that looks like a Python project
PythonEnv pythonEnv(const std::string& root);
std::string projectPython(const std::string& file, const std::string& workspace);  // the program that runs it, or ""
std::string pythonVersionIn(const std::string& text);  // first "3.x" in a text

#pragma once

#include "MeshLoading.h"

class ViewerWindow;

std::optional<parser::Result> readExtensionMesh(const std::string& filename, std::string& error);
int runExtensionCommand(int argc, char* argv[]);
void setupExtensions(ViewerWindow& window);

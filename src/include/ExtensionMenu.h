#pragma once

#include <QStringList>
#include <functional>

class QAction;
class QMainWindow;

QStringList installedExtensionNames();
QAction* addExtensionMenu(QMainWindow& window, std::function<void(bool)> refresh);

// SPDX-License-Identifier: GPL-3.0-or-later
// macOS has no Vulkan of its own: the application carries MoltenVK, which runs it on Metal.
#pragma once
#include <QCoreApplication>
#include <QFile>

namespace omc {

inline QString moltenVk() // empty anywhere else
{
#ifdef Q_OS_MACOS
    if (qEnvironmentVariableIsSet("OMC_NO_GPU")) return {}; // for the tests
    if (!qEnvironmentVariableIsSet("MVK_CONFIG_LOG_LEVEL")) qputenv("MVK_CONFIG_LOG_LEVEL", "1"); // errors only
    QStringList l{QCoreApplication::applicationDirPath() + "/../Frameworks/libMoltenVK.dylib"};
#ifdef OMC_MOLTENVK
    l << QStringLiteral(OMC_MOLTENVK);
#endif
    for (auto &f : l) if (QFile::exists(f)) return f;
#endif
    return {};
}

} // namespace omc

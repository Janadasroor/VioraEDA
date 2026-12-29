/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file python_embed.cpp
 * @brief Embedded Python initialization for VioSpice.
 *
 * This file is compiled separately from Qt headers to avoid macro collisions
 * between Python.h and Qt's MOC system (slots, signals, emit keywords).
 */

#ifdef HAVE_PYTHON
#include <Python.h>
#endif

#include <QDebug>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

#ifdef HAVE_PYTHON

void initEmbeddedPython() {
    QString appDir = QCoreApplication::applicationDirPath();

#ifdef _WIN32
    // Ensure PYTHONHOME and PYTHONPATH point to the installation directory if not set
    if (qEnvironmentVariableIsEmpty("PYTHONHOME")) {
        QString baseDir = QDir(appDir).absoluteFilePath("..");
        if (QFile::exists(appDir + "/python314.zip")) {
            qputenv("PYTHONHOME", appDir.toLocal8Bit());
            qputenv("PYTHONPATH", (appDir + "/python314.zip").toLocal8Bit());
        } else if (QFile::exists(baseDir + "/lib/python314.zip")) {
            qputenv("PYTHONHOME", baseDir.toLocal8Bit());
            qputenv("PYTHONPATH", (baseDir + "/lib/python314.zip").toLocal8Bit());
        }
    }
#endif
    
    PyConfig config;
    PyConfig_InitIsolatedConfig(&config);

    config.site_import = 1;
    config.user_site_directory = 1;
    config.write_bytecode = 0;

#ifdef _WIN32
    // Set Python home to the application directory so it finds bundled python3xx.zip
    std::wstring wAppDir = QDir::toNativeSeparators(appDir).toStdWString();
    PyConfig_SetString(&config, &config.home, wAppDir.c_str());
#endif

    PyStatus status = Py_InitializeFromConfig(&config);
    if (PyStatus_Exception(status)) {
        qWarning() << "Embedded Python failed to initialize:"
                   << (PyStatus_IsError(status) ? "error" : "exit");
        PyConfig_Clear(&config);
        return;
    }
    PyConfig_Clear(&config);

    // Compute the path to the VioSpice python/ directory
    // AppImage layout: /usr/bin/viospice -> /usr/python/
    // Dev layout: /build/viospice -> /python/
    QStringList candidates = {
        QDir(appDir).absoluteFilePath("../python"),  // AppImage
        QDir(appDir).absoluteFilePath("../../python"), // Dev build/
        QDir::current().absoluteFilePath("python")   // Fallback
    };

    QString vspicePythonDir;
    for (const QString& cand : candidates) {
        if (QDir(cand + "/vspice").exists()) {
            vspicePythonDir = cand;
            break;
        }
    }

    // Add user site-packages dynamically using the site module
    PyRun_SimpleString(
        "import sys, os, site\n"
        "_p = site.getusersitepackages()\n"
        "if _p not in sys.path:\n"
        "    sys.path.insert(0, _p)\n"
        "del _p\n"
    );

    auto addSysPathSafe = [](const QString& dirPath, bool prepend) {
        PyObject* sysPath = PySys_GetObject("path"); // borrowed ref
        if (!sysPath || !PyList_Check(sysPath)) return;
        const QByteArray utf8 = dirPath.toUtf8();
        PyObject* pyStr = PyUnicode_DecodeUTF8(utf8.constData(), utf8.size(), "surrogateescape");
        if (!pyStr) {
            PyErr_Clear();
            return;
        }
        int contains = PySequence_Contains(sysPath, pyStr);
        if (contains == 0) {
            if (prepend) {
                PyList_Insert(sysPath, 0, pyStr);
            } else {
                PyList_Append(sysPath, pyStr);
            }
        }
        if (PyErr_Occurred()) PyErr_Clear();
        Py_DECREF(pyStr);
    };

    // If we are in an AppImage, also add bundled site-packages
    if (!vspicePythonDir.isEmpty()) {
        QString bundledSitePackages = QDir(vspicePythonDir).absoluteFilePath("site-packages");
        if (QDir(bundledSitePackages).exists()) {
            addSysPathSafe(bundledSitePackages, false);
            qDebug() << "Added bundled site-packages:" << bundledSitePackages;
        }
    }

    // Add the computed VioSpice python/ directory to sys.path
    if (!vspicePythonDir.isEmpty()) {
        QString pyPath = QDir(vspicePythonDir).absolutePath();
        addSysPathSafe(pyPath, true);
        qDebug() << "VioSpice Python path added:" << pyPath;
    } else {
        qWarning() << "[EmbeddedPython] Could not find VioSpice python/ directory!";
    }

    qDebug() << "Embedded Python initialized — `import vspice` available from within the app";
}

void shutdownEmbeddedPython() {
    if (Py_IsInitialized()) {
        Py_Finalize();
    }
}

#else

void initEmbeddedPython() {}
void shutdownEmbeddedPython() {}

#endif

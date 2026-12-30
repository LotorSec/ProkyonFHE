#pragma once
#include <QProcess>
#include <QProcessEnvironment>

// Native compute and preview helpers don't need the GUI's inherited environment.
// Keep device visibility restrictions. Only the owner desktop and an explicit SSH job
// can use the local agent socket. No forwarding is enabled by this helper.
namespace Prokyon {
enum class Child { Cpu, Accelerator, Ssh, DesktopQuery, DesktopSession };

inline void prepareChild(QProcess &process, Child role = Child::Cpu) {
    QProcessEnvironment env;
    env.insert("PATH", "/usr/bin:/bin");
    env.insert("LC_ALL", "C.UTF-8");
    if (role == Child::DesktopQuery || role == Child::DesktopSession) {
        for (const char *name : {"HOME", "XDG_RUNTIME_DIR", "XDG_CONFIG_HOME", "XDG_SESSION_ID",
                                 "WAYLAND_DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE", "DBUS_SESSION_BUS_ADDRESS",
                                 "OMARCHY_PATH"}) {
            if (qEnvironmentVariableIsSet(name)) env.insert(name, qEnvironmentVariable(name));
        }
    }
    // A terminal connection can start the desktop. Keep session integration,
    // input methods, accessibility and device restrictions without exporting
    // the initiating shell's general configuration to a long-lived process.
    if (role == Child::DesktopSession) {
        env.remove("LC_ALL");
        for (const char *name : {"LANG", "LANGUAGE", "LC_ALL", "LC_CTYPE", "LC_MESSAGES", "LC_TIME",
                                 "LC_NUMERIC", "TZ", "DISPLAY", "XAUTHORITY", "XDG_SESSION_TYPE",
                                 "XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP", "XDG_DATA_HOME",
                                 "XDG_DATA_DIRS", "XDG_CONFIG_DIRS", "XDG_CACHE_HOME", "XDG_STATE_HOME",
                                 "XDG_ACTIVATION_TOKEN", "DESKTOP_STARTUP_ID", "AT_SPI_BUS_ADDRESS",
                                 "QT_ACCESSIBILITY", "QT_IM_MODULE", "QT_IM_MODULES", "QT_FONT_DPI",
                                 "QT_SCREEN_SCALE_FACTORS", "QT_WAYLAND_DISABLE_WINDOWDECORATION",
                                 "XMODIFIERS", "QT_QPA_PLATFORM",
                                 "QT_QPA_PLATFORMTHEME", "QT_SCALE_FACTOR", "QT_QUICK_BACKEND",
                                 "QSG_RHI_BACKEND", "LIBGL_ALWAYS_SOFTWARE", "XCURSOR_THEME", "XCURSOR_SIZE"}) {
            if (qEnvironmentVariableIsSet(name)) env.insert(name, qEnvironmentVariable(name));
        }
    }
    if (role == Child::Ssh || role == Child::DesktopSession) {
        const auto socket = qEnvironmentVariable("SSH_AUTH_SOCK");
        if (socket.startsWith('/')) env.insert("SSH_AUTH_SOCK", socket);
    }
    if (role == Child::Accelerator || role == Child::DesktopSession) {
        for (const char *name : {"CUDA_VISIBLE_DEVICES", "CUDA_DEVICE_ORDER"}) {
            if (qEnvironmentVariableIsSet(name)) env.insert(name, qEnvironmentVariable(name));
        }
    } else {
        env.insert("CUDA_VISIBLE_DEVICES", "");
    }
    process.setProcessEnvironment(env);
    QProcess::UnixProcessParameters params;
    params.flags = QProcess::UnixProcessFlag::CloseFileDescriptors | QProcess::UnixProcessFlag::DisableCoreDumps;
    process.setUnixProcessParameters(params);
}
}

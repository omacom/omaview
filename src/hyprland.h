#pragma once

#include <QByteArray>
#include <QSize>

namespace hyprland {

// Asks Hyprland to resize this process's window and center it again. A
// floating window there keeps the size it opened at when the app resizes
// itself, showing what's drawn at the new size clipped to the old one; the
// compositor has to do it. False when this isn't Hyprland.
bool reshape(QSize size);

// The monitor Hyprland opens new windows on, in logical pixels, less the bar
// and any other edge kept clear. Qt can't say: on Wayland it knows a window's
// screen only once it shows, and its desktop size spans every monitor. Empty
// when this isn't Hyprland.
QSize focusedMonitor();
// The same, read from the answer Hyprland gives to j/monitors.
QSize focusedMonitor(const QByteArray &monitorsJson);

}  // namespace hyprland

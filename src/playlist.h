#pragma once

#include <QString>
#include <QStringList>

namespace playlist {

// What a file is, by its extension.
enum class Kind { None, Picture, Video, Audio };
Kind kind(const QString &path);

bool picture(const QString &path);

// The files in a file's folder that belong with it, the file among them, in
// natural order (2 before 10). Videos go with everything, but songs and
// pictures don't mix: a folder of photos doesn't play its voice memos, and an
// album doesn't show its cover.jpg as a track.
QStringList siblings(const QString &path);
// A folder's files, in natural order: its pictures and videos when it has
// more pictures than songs, as a camera's does, and otherwise its songs and
// videos, so an album's cover isn't one of its tracks. With its subfolders,
// theirs come too, each folder's files together and before its subfolders'.
// Hidden folders are left out, and a link to a folder isn't followed, so a
// link back up the tree can't go round for ever.
QStringList folder(const QString &directory, bool subfolders = false);
// The start a folder's files share, its path with one slash on the end:
// "/home/me/" for "/home/me", and "/" for "/" rather than "//".
QString root(const QString &directory);

}  // namespace playlist

// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QKeySequence>
#include <QObject>
#include <functional>
#include <memory>

namespace mmp::qtapp
{
QKeySequence albumShortcut(int encoded);
int encodeAlbumShortcut(const QKeySequence &sequence);
class AlbumHotkey final
{
  public:
    explicit AlbumHotkey(std::function<void()> callback);
    ~AlbumHotkey();
    bool set(int encoded);

  private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
} // namespace mmp::qtapp

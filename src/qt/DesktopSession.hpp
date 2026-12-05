// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QObject>
#include <mmp/sdk/Avatar.hpp>
#include <QString>
#include <filesystem>
#include <functional>
#include <memory>

namespace mmp { class Character; }
namespace mmp::qtapp
{
class WindowSurfaces;
class DesktopSession final : public QObject
{
  public:
    using ModelLoader = std::function<mmp::sdk::AvatarRef(const std::filesystem::path &)>;
    using SurfacesFactory = std::function<std::unique_ptr<WindowSurfaces>()>;
    explicit DesktopSession(std::filesystem::path shaders, QObject *parent = nullptr,
                            ModelLoader loader = {}, SurfacesFactory surfaces = {});
    ~DesktopSession() override;
    void start(const QString &file, bool details);
    void activate(const QString &file, bool details);
    void choose(unsigned id = 0);
    void command(const QString &qualifiedCommand);
    void load(std::filesystem::path file, bool details, unsigned id = 0);
  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}

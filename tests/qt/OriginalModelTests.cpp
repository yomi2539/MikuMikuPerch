// SPDX-License-Identifier: GPL-3.0-only
#include "pmx/OriginalModel.hpp"
#include "QtRenderer.hpp"
#include "PetMotion.hpp"
#include <QApplication>
#include <QFile>
#include <QDir>
#include <QSettings>
#include <QStandardPaths>
#include <QScopeGuard>
#include <QUuid>
#include <QTemporaryDir>
#include <filesystem>
#include <iostream>
using namespace mmp;
using namespace mmp::qtapp;
static void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main(int argc,char** argv)
{
    QApplication app(argc,argv);
    try {
        auto args=app.arguments();
        check(args.size()==3,"expected model and shader paths");
        auto actor=openOriginalModel(args[1].toStdU16String());
        auto state=actor->CurrentState();
        check(state->original && actor->info().providerId=="mmp.pmx","PMX did not open through native MMD solver");
        check(actor->CanSit() && actor->CanWalk(),"missing PMX rig capabilities");
        actor->SetProcedural(false,false,false);
        QtRenderer renderer(args[2].toStdU16String());
        auto image=[&]{return renderer.render(*state,actor->Lighting(),{256,320});};
        auto initial=image();
        check(initial==image(),"loading a second texture changed a previous texture unit on first render");
        int visible=0,transparent=0;
        for(int y=0;y<initial.height();++y)for(int x=0;x<initial.width();++x){
            const auto p=initial.pixelColor(x,y);
            visible+=p.alpha()>220 && p.green()>p.red()+20;transparent+=p.alpha()==0;
        }
        check(visible>150 && transparent>150,"missing textured PMX or transparent background");
        PetMotion motion;motion.setAutomatic(false);motion.setActivity(PetActivity::Sit);
        for(int i=0;i<120;++i)actor->Update(1./60,[&](RigBridge&r,RigPose&p,double dt){motion.apply(r,p,dt);});
        check(image()!=initial,"sitting failed to animate the PMX mesh");
        renderer.setQuality(true,4);
        renderer.setMotionBlur(true);
        image();
        actor->Update(1./60,[](RigBridge& rig,RigPose& pose,double){
            pose.boneKeys.at(size_t(rig.Description().boneAliases.at(L"センター"))).position.x+=2;
        });
        const auto moving=image(), stationary=image();
        check(moving!=stationary,"motion blur did not respond to the previous pose");
        check(stationary==image(),"static geometry retained a stale motion trail");
        QStandardPaths::setTestModeEnabled(true);
        app.setOrganizationName("");
        app.setApplicationName("PerchToonTest" + QUuid::createUuid().toString(QUuid::Id128));
        QTemporaryDir toon;
        check(toon.isValid(), "shared toon fixture directory");
        QImage shared(4,4,QImage::Format_RGBA8888); shared.fill(Qt::white);
        const auto toonFolder = toon.filePath(QStringLiteral("共通トゥーン 空间"));
        check(QDir().mkpath(toonFolder), "Unicode shared toon fixture directory");
        // The loader normalizes this component and uses native separators on Windows.
        const auto toonFile = QDir(toonFolder).filePath("./toon01.bmp");
        check(shared.save(toonFile), "shared toon BMP fixture");
        const auto configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        const auto cleanup = qScopeGuard([&]{ QDir(configDir).removeRecursively(); });
        check(QDir().mkpath(configDir), "shared toon config directory");
        QSettings settings(QDir(configDir).filePath("desktop.ini"), QSettings::IniFormat);
        settings.setValue("Mascot/ToonFolder", QDir(toonFolder).filePath(".")); settings.sync();
        auto customToon = openOriginalModel(args[1].toStdU16String());
        const auto &loaded = *customToon->CurrentState()->scene.model;
        const std::filesystem::path selectedToon(toonFile.toStdU16String());
        bool boundShared = false;
        for (const auto &texture : loaded.textures)
            if (std::filesystem::equivalent(texture.path, selectedToon)) boundShared = true;
        check(boundShared, "PMX shared toon did not load from the saved custom folder");
        check(!loaded.materials.empty() && loaded.materials.front().textures.contains("toon"), "shared toon was not bound to the PMX material");
        const auto toonIndex = loaded.materials.front().textures.at("toon").texture;
        check(toonIndex >= 0 && size_t(toonIndex) < loaded.textures.size() && std::filesystem::equivalent(loaded.textures[size_t(toonIndex)].path, selectedToon),
              "PMX toon material is not using the configured shared texture");
        QTemporaryDir dir;QFile truncated(dir.filePath("broken.pmx"));
        check(truncated.open(QIODevice::WriteOnly),"cannot create invalid fixture");truncated.write("PMX ",4);truncated.close();
        bool rejected=false;
        try{openOriginalModel(truncated.fileName().toStdU16String());}catch(const std::exception&){rejected=true;}
        check(rejected,"truncated PMX was accepted");
        std::cout<<"PMX first frame, textures, seated mesh, image alpha and invalid-file checks passed\n";
    }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}

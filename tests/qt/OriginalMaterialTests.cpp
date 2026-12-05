// SPDX-License-Identifier: GPL-3.0-only
#include "QtTestSupport.hpp"
#include "pmx/OriginalModel.hpp"
#include "QtRenderer.hpp"
#include <QFileInfo>
#include <QDir>
#include <cstdio>
using namespace mmp::qtapp;
using namespace perchtest;
int main(int argc,char **argv){QApplication app(argc,argv);ApplicationPaths paths(app,"PerchMaterialTest");
    try {
        require(argc==4,"MODEL SHADERS OUTPUT required");
        auto actor=openOriginalModel(std::filesystem::path(argv[1]));actor->SetProcedural(false,false,false);
        QtRenderer renderer{std::filesystem::path(argv[2])};const auto state=actor->CurrentState();
        auto light=actor->Lighting();light.direction={.25f,.4f,.8f};
        const QSize size(400,500);const auto camera=QtRenderer::frameModel(*state,size);
        QDir dir(QString::fromLocal8Bit(argv[3]));require(dir.mkpath("."),"cannot make material proof directory");
        auto shot=[&](const char *name){auto image=renderer.render(*state,light,size,camera);require(image.save(dir.filePath(QString::fromLatin1(name)+".png")),"cannot save material proof");return image;};
        auto changes=[](const QImage &a,const QImage &b){int n=0;for(int y=0;y<a.height();++y)for(int x=0;x<a.width();++x)n+=a.pixel(x,y)!=b.pixel(x,y);return n;};
        renderer.setQuality(false,1);const auto base=shot("base");require(base==shot("repeat"),"static material changed between identical renders");
        renderer.setQuality(false,4);const auto aa=shot("aa");require(changes(base,aa)>0,"MSAA did not change material edge pixels");
        int shadow=0;
        for(const auto &direction:{mmp::Vec3{.25f,.4f,.8f},mmp::Vec3{.25f,.4f,-.8f},mmp::Vec3{-.7f,.6f,.3f}}){light.direction=direction;renderer.setQuality(false,4);auto before=shot("no-shadow");renderer.setQuality(true,4);auto after=shot("shadow");shadow=std::max(shadow,changes(before,after));}
        require(shadow>10,"shared toon fallback or self-shadow did not affect a valid 3D PMX");
        renderer.setQuality(false,4);light.direction={.25f,.4f,.8f};const auto lit=shot("light-front");light.direction={-.25f,-.4f,-.8f};const auto relit=shot("light-back");require(changes(lit,relit)>10,"light direction did not affect a model using common toon");
        renderer.setMaterialOptions(0,0);const auto noEdge=shot("no-edge");require(changes(relit,noEdge)>10,"PMX outline width did not affect pixels");
        renderer.setMaterialOptions(32,0);const auto limited=shot("textures-32");require(changes(noEdge,limited)>10,"128-pixel patterned texture did not respond to 32-pixel limit");
        std::printf("material changes: MSAA=%d shadow=%d light=%d edge=%d texture=%d\n",changes(base,aa),shadow,changes(lit,relit),changes(relit,noEdge),changes(noEdge,limited));
    }catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}

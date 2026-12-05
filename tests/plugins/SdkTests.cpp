// SPDX-License-Identifier: GPL-3.0-only
#include <mmp/sdk/Avatar.hpp>
#include <QCoreApplication>
#include <cstdio>
using namespace mmp::sdk;
class Raster final : public Avatar {
 public:
 AvatarInfo info() const override { return {"test.raster","Raster",QUrl::fromLocalFile("/raster.model"),{"mouth"},{}}; }
 AvatarFrame render(const RenderRequest &r) override { AvatarFrame f;f.image=QImage(r.logicalSize,QImage::Format_ARGB32_Premultiplied);f.image.fill(Qt::transparent);f.image.setPixelColor(2,2,Qt::red);f.anchors.insert("head",{.5,.2});return f; }
 void advance(double,const AvatarInput &i) override { input_=i; }
 void reset() override {}
};
int main(int argc,char**argv){QCoreApplication app(argc,argv);auto avatar=adoptAvatar(new Raster);avatar->SetMouth({1,0,0,0,0,0},true);avatar->Update(.1);auto f=avatar->render(RenderRequest{{16,16}});
 RenderRequest huge{{19200,24000}};huge.dpr=2;const auto pixels=huge.pixelSize();if(pixels.width()>4096||pixels.height()>4096||qint64(pixels.width())*pixels.height()>4194304)return 1;
 if(avatar->humanoid()||avatar->motion()||!avatar->input().mouthActive||avatar->input().mouth[0]!=1||f.image.pixelColor(2,2)!=Qt::red||f.anchors.value("head")!=QPointF(.5,.2))return 1;
 std::puts("SDK software avatar works without a skeleton or renderer dependency");}

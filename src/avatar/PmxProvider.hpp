// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <mmp/sdk/Plugin.hpp>
#include "pmx/OriginalModel.hpp"
namespace mmp::qtapp {
class PmxProvider final:public mmp::sdk::AvatarProvider {
 public:
 mmp::sdk::ProviderInfo info()const override{return {"mmp.pmx","PMX",{"*.pmx"}};}
 mmp::sdk::AvatarRef load(const QUrl&source,const mmp::sdk::Cancel&cancelled,QString*error)override{
  if(cancelled&&cancelled())return {};
  try {auto result=openOriginalModel(std::filesystem::path(source.toLocalFile().toStdU16String()));if(cancelled&&cancelled())return {};return mmp::sdk::adoptAvatar(result.release());}
  catch(const std::exception&e){if(error)*error=QString::fromUtf8(e.what());return {};}
 }
};
}

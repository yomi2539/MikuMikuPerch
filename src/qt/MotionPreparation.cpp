// SPDX-License-Identifier: GPL-3.0-only
#include "MotionPreparation.hpp"
namespace mmp::qtapp {
namespace {
struct Lease {std::shared_ptr<mmp::sdk::MotionPlayback>owner;mmp::sdk::MotionRef clip;};
mmp::sdk::MotionRef retain(mmp::sdk::MotionRef clip,const std::shared_ptr<mmp::sdk::MotionPlayback>&owner){if(!clip)return {};auto lease=std::make_shared<Lease>(Lease{owner,std::move(clip)});return mmp::sdk::MotionRef(lease,lease->clip.get());}
}
std::vector<MotionLoadResult> prepareMotionTargets(const std::vector<MotionLoadRequest>&requests){
 std::vector<MotionLoadResult>results;results.reserve(requests.size());
 for(const auto&request:requests){MotionLoadResult result;try{
  if(!request.owner)result.error="Motion target is no longer available";
  else {result.clip=retain(request.owner->prepare(request.body,&result.error),request.owner);
   if(result.clip&&!request.expression.isEmpty())result.expression=retain(request.owner->prepare(request.expression,&result.error),request.owner);
   if(!result.clip||(!request.expression.isEmpty()&&!result.expression)){result.clip.reset();if(result.error.isEmpty())result.error="Motion provider did not prepare the requested clip";}
  }
 }catch(const std::exception&e){result.clip.reset();result.error=QString::fromUtf8(e.what());}catch(...){result.clip.reset();result.error="Unknown motion preparation error";}
 results.push_back(std::move(result));}
 return results;
}
}

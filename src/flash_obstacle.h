#pragma once
#include "ledge_route.h"

namespace flashobstacle {
using ledgeroute::V;
template<class Cast> bool LowTop(Cast cast,V center,V outward,float halfHeight,V& top) {
  V hit{},normal{};
  float rise=halfHeight+.15f;
  if (cast(center+outward*.2f+V{0,rise,0},outward*-.8f,hit,normal)
      && ledgeroute::Dot(normal,outward)>.6f) return false;
  // Sample narrow parapets before the body reaches the corner's collision limit.
  for (float inset:{.14f,.20f,.28f,.40f,.55f}) {
    if (cast(center-outward*inset+V{0,rise,0},{0,-(rise+.1f),0},hit,normal)
        && normal.y>.8f && hit.y>=center.y-.1f && hit.y<=center.y+halfHeight+.1f) {
      top=hit;return true;
    }
  }
  return false;
}
struct Crest {
  V rise{},over{},land{};
  float height=0;
};
// A top within `maxRise` of the feet that the body can run up and over, on the wall hit at `face` facing `outward`.
template<class Cast> bool FindCrest(Cast cast,V center,V face,V outward,float halfHeight,float maxRise,Crest& crest) {
  V n=ledgeroute::Unit(V{outward.x,0,outward.z}),hit{},normal{};
  if (ledgeroute::Dot(n,n)<.5f) return false;
  float feet=center.y-halfHeight,from=feet+maxRise+.25f,top=0;
  bool found=false;
  // A ray that starts inside a taller wall passes through its one-sided faces, so only real tops answer.
  for (float inset:{.06f,.12f,.25f})
    if (cast(V{face.x-n.x*inset,from,face.z-n.z*inset},V{0,-(maxRise+.15f),0},hit,normal) && normal.y>.8f) {
      top=hit.y;found=true;break;
    }
  if (!found) return false;
  if (top-feet<.2f) return false;
  constexpr float kLand=.45f;
  for (float y:{top+.06f,top+halfHeight,top+2*halfHeight})
    if (cast(V{face.x+n.x*.3f,y,face.z+n.z*.3f},n*-(.3f+kLand+.1f),hit,normal)) return false;
  float lift=top+2*halfHeight+.05f-center.y;
  if (lift>0 && cast(center,V{0,lift,0},hit,normal)) return false;
  float distance=std::clamp(ledgeroute::Dot(center-face,n),.14f,.3f);
  crest.rise={face.x+n.x*distance,top+halfHeight+.04f,face.z+n.z*distance};
  crest.over=crest.rise-n*(distance+.05f);
  crest.land=crest.rise-n*(distance+kLand);
  crest.height=top-feet;
  return true;
}
}

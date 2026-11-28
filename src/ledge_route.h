#pragma once
#include <algorithm>
#include <cmath>

namespace ledgeroute {
struct V { float x=0,y=0,z=0; };
inline V operator+(V a,V b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
inline V operator-(V a,V b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
inline V operator*(V a,float s) { return {a.x*s,a.y*s,a.z*s}; }
inline float Dot(V a,V b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline float Length(V a) { return std::sqrt(Dot(a,a)); }
inline V Unit(V a) { float n=Length(a); return n>0.0001f?a*(1/n):V{}; }
struct Route {
  V points[3]{};
  int next=3;
  float elapsed=0,stalled=0,lastDistance=1000;
  bool failed=false;
  bool Active() const { return next<3; }
};

inline V Velocity(Route& route,V feet,float speed,float dt) {
  if (!route.Active() || dt<=0) return {};
  route.elapsed+=dt;
  float distance=Length(route.points[route.next]-feet);
  if (distance<0.08f) {
    ++route.next; route.stalled=0; route.lastDistance=1000;
    if (!route.Active()) return {};
    distance=Length(route.points[route.next]-feet);
  }
  route.stalled=distance<route.lastDistance-0.002f?0:route.stalled+dt;
  route.lastDistance=distance;
  if (route.elapsed>5 || route.stalled>.6f) { route.failed=true; route.next=3; return {}; }
  return Unit(route.points[route.next]-feet)*std::min(speed,distance/dt);
}
}

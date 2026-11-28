#include "surface_run.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "flash_roll.h"
#include "glide_anim.h"
#include <cstring>
#include "grapple.h"
#include "hook.h"
#include "player_character.h"
#include "climb.h"
#include "ledge_route.h"
#include "flash_obstacle.h"

namespace surfacerun {
namespace {
constexpr uintptr_t kClimbMove = 0x8F5F60;
// The hang logic (state 76, "Hang"): while in the climb or jump state it takes any downward-facing
// surface the game's own probe finds (normal y < -0.92 at +1092) and switches to the hang, which
// is what pulled Flash off flat walls near ledges. One call site, skipped while he runs.
constexpr uintptr_t kHangLogic = 0xAACEF0;
constexpr uintptr_t kHangLogicSite = 0xB1B9B5;
constexpr uintptr_t kClimbState = 0x11A2E2C;
constexpr uintptr_t kFallState = 0x11A2E34;
constexpr uintptr_t kChangeState = 0x403720;
constexpr uintptr_t kMayClimb = 0x8F5DA0;
constexpr uintptr_t kFrameTime = 0x8B4120;
constexpr uintptr_t kJumpPressed = 0x886D00;
constexpr uintptr_t kFindEntry = 0x651E40;
constexpr uintptr_t kAnimId = 0x945980;
constexpr uintptr_t kRequest = 0x4D7B30;
constexpr uint32_t kOwnTransform=0x800000;
using LogicFn = void(__cdecl*)(int);
using MoveFn = int(__cdecl*)(int, int16_t, int, int, float*);
using StateFn = int(__fastcall*)(int, void*, int);
using TestFn = bool(__cdecl*)(int);
using TimeFn = double(__cdecl*)();
using IdFn = int(__cdecl*)(const char*);
using FindFn = int(__fastcall*)(int, void*, int, int);
using RequestFn = bool(__fastcall*)(int, void*, int, int);

template<class T> T& At(int p, int off) { return *reinterpret_cast<T*>(p + off); }
struct Vec { float x, y, z; };
Vec operator+(Vec a, Vec b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Vec operator-(Vec a, Vec b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Vec operator*(Vec a, float b) { return {a.x*b,a.y*b,a.z*b}; }
float Dot(Vec a, Vec b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Vec Cross(Vec a, Vec b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
float Length(Vec a) { return sqrtf(Dot(a,a)); }
Vec Unit(Vec a) { float n=Length(a); return n>0.0001f ? a*(1.0f/n) : Vec{0,0,0}; }
Vec Plane(Vec a, Vec n) { return a-n*Dot(a,n); }
struct Runner {
  ledgeroute::Route ledge;
  float attachHeight=0;
  int character=0, instance=0, renderComponent=0, anim=-1;
  bool active=false, ownsTransform=false, previousOwnTransform=false;
  float cooldown=0, idle=0, unsupported=0, bypass=0, clearance=0.12f;
  Vec normal{0,1,0}, forward{0,0,1}, facing{0,0,1};
  Vec bodyUp{0,1,0}, bodyFacing{0,0,1};  // what the model shows, eased toward normal and facing
  // The stick's forward and right on the surface, read once per push and kept while it is held.
  Vec steerForward{0,0,1}, steerRight{1,0,0};
  int16_t steerAngle=0;
  bool steerHeld=false;
  float sideSign=1;
  Vec lastPosition{};
  Vec wallNormal{0,0,1};                 // the last wall run on, for the hop when an overhang above it runs out
  float sinceWall=1;
  float stall=0, progress=0, blocked=0;
  int stallTries=0;
  bool crest=false;                      // running a fixed route up and over a short top
  float crestTime=0;
  Vec crestInward{0,0,1};
};
std::vector<Runner> runners;

bool enabled=false;
float speed=7.5f;
constexpr float kTopOutRise=.5f;    // share of the run speed the hop at a wall's top goes up at
constexpr float kTopOutCarry=.35f;  // and the share it carries over the edge
constexpr float kCrestRise=1.5f;    // tallest top above the feet that is run up and over in one move
constexpr float kCrestLimit=.7f;    // seconds before a blocked run-up lets go with a hop
constexpr float kBodyRate=14.0f;    // per second, how fast the model turns onto a new surface
constexpr float kStallTime=.2f;     // seconds of pushing without moving before the run tries something else
constexpr float kFlatFacing=.7f;    // |normal.y| from which a surface steers like a floor or ceiling
constexpr float kFeelLift=.1f;      // the feeler rays start this far off the surface side of the centre
constexpr float kFeelReach=.75f;    // length of the rays spread around the body
constexpr float kTurnRate=12.0f;    // per second, how fast the run leans onto what it feels
constexpr float kEdgeRate=30.0f;    // and how fast it rounds an edge once nothing is under it
constexpr float kApproach=12.0f;    // per second, how fast the body may close on a face it is near
constexpr float kLift=.2f;          // how far a blocked run rises off its surface to pass what is in the way
constexpr float kSky=1.6f;          // clear height over him for a top to count as a roof

// The resource name precedes GameObject's duplicate-name suffixing.
bool IsFlashName(int c) {
  if (!enabled) return false;
  const char* name=playercharacter::ResourceName(c);
  return name && _stricmp(name,"Flash")==0;
}
bool IsFlash(int c) { return IsFlashName(c) && playercharacter::HumanSlot(c)>=0; }
void ReleaseTransform(int c,Runner& r) {
  if (r.ownsTransform && !r.previousOwnTransform) At<uint32_t>(c,132)&=~kOwnTransform;
  r.ownsTransform=false;
}
Runner& Get(int c) {
  for (auto& r:runners) if (r.character==c) {
    if (r.instance!=At<int>(c,4104) || r.renderComponent!=At<int>(c,424)) {
      ReleaseTransform(c,r); r=Runner{};
    }
    r.character=c; r.instance=At<int>(c,4104); r.renderComponent=At<int>(c,424);
    return r;
  }
  runners.push_back(Runner{});
  auto& r=runners.back(); r.character=c; r.instance=At<int>(c,4104); r.renderComponent=At<int>(c,424);
  return r;
}
Runner* Find(int c) {
  for (auto& r:runners) if (r.character==c && r.instance==At<int>(c,4104) && r.renderComponent==At<int>(c,424)) return &r;
  return nullptr;
}
bool InClimb(int c) { return At<uint16_t>(c,1270)==*reinterpret_cast<uint16_t*>(kClimbState); }

bool Ray(int c, Vec start, Vec extent, Vec& hit, Vec& normal) {
  if (!grapple::CastClimbRay(c,&start.x,&extent.x,&hit.x,&normal.x)) return false;
  float length=Length(normal);
  if (!std::isfinite(length) || length<0.5f || length>1.5f) return false;
  normal=normal*(1.0f/length);
  if (Dot(normal,extent)>0) normal=normal*-1.0f;
  return true;
}

void Orient(int c, Vec up, Vec forward) {
  // The body faces down the negative of its third row (v9 ran up walls facing the ground), so the
  // travel direction goes in negated; the right axis follows so the frame stays right-handed.
  forward=forward*-1.0f;
  Vec right=Unit(Cross(up,forward));
  forward=Unit(Cross(right,up));
  Vec axes[3]={right,up,forward};
  // The dive tilt visibly pitches the body through the two matrices on the object at +3500 (rows
  // right, up, forward), so the frame goes there first, before anything that could bail out.
  int body=At<int>(c,3500);
  if (body) {
    for (int offset : {64,128}) {
      float* m=reinterpret_cast<float*>(body+offset);
      for (int row=0;row<3;++row) { m[row*4]=axes[row].x; m[row*4+1]=axes[row].y; m[row*4+2]=axes[row].z; }
    }
  }
  // The per-frame pass sub_A2BFA0 copies the character's own matrix at +4224 into the GameObject
  // after every update, so that matrix is the one the renderer ends up with; rows keep their scale.
  {
    float* source=reinterpret_cast<float*>(c+4224);
    for (int row=0;row<3;++row) {
      float* v=source+row*4;
      float scale=sqrtf(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);
      if (!std::isfinite(scale) || scale<0.001f || scale>100.0f) scale=1.0f;
      v[0]=axes[row].x*scale; v[1]=axes[row].y*scale; v[2]=axes[row].z*scale;
    }
    // The skipped rebuild also carried the position, so the translation row is kept current here.
    Vec position=At<Vec>(c,92);
    source[12]=position.x; source[13]=position.y; source[14]=position.z; source[15]=1.0f;
  }
  alignas(16) float matrix[16];
  std::memcpy(matrix,reinterpret_cast<const void*>(c+336),sizeof(matrix));
  for (int row=0;row<3;++row) {
    float* v=matrix+row*4;
    float scale=sqrtf(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);
    if (!std::isfinite(scale) || scale<0.001f || scale>100.0f) return;
    v[0]=axes[row].x*scale; v[1]=axes[row].y*scale; v[2]=axes[row].z*scale;
  }
  // MagnetWalkAddon uses the GameObject setter to update the render hierarchy.
  using MatrixFn=int(__fastcall*)(int,void*,const float*);
  reinterpret_cast<MatrixFn>(0x692A90)(c+16,nullptr,matrix);
}

void Detach(int c, Runner& r, bool jump) {
  r.ledge.next=3;
  r.active=false; r.crest=false; r.cooldown=0.35f;
  ReleaseTransform(c,r);
  At<uint16_t>(c,3692)=0; At<float>(c,3696)=0;
  reinterpret_cast<StateFn>(kChangeState)(c,nullptr,*reinterpret_cast<int*>(kFallState));
  At<uint8_t>(c,140)=0;
  At<float>(c,1188)=0;
  Vec velocity=r.facing*(speed*0.5f)+r.normal*(jump?3.0f:0.5f);
  At<Vec>(c,4112)=velocity; At<Vec>(c,3760)=velocity;
  int fall=At<int16_t>(c,610);
  if (fall>=0) reinterpret_cast<RequestFn>(kRequest)(c,nullptr,fall,0);
  float yaw=At<float>(c,436);
  Orient(c,{0,1,0},{sinf(yaw),0,cosf(yaw)});
}

float RoofClearance(int c) {
  int resource=At<int>(c,4104);
  return (At<float>(resource,60)-At<float>(resource,56))*At<float>(c,4192)*.5f+.02f;
}

bool RoofReady(int c,Vec normal,Vec surfaceNormal,Vec hit) {
  float bottom=At<float>(c,96)+At<float>(At<int>(c,4104),56)*At<float>(c,4192);
  return surfaceNormal.y>.8f && normal.y>.95f && bottom>=hit.y-.01f;
}

void FinishRoof(int c,Runner& r,Vec direction,float amount) {
  Vec forward=Unit(Plane(direction,{0,1,0}));
  if (Dot(forward,forward)<.5f) forward=Unit(Plane(r.forward,{0,1,0}));
  At<float>(c,436)=atan2f(forward.x,forward.z);
  Detach(c,r,false);
  At<Vec>(c,4112)=forward*(amount*flashroll::Speed(c,speed));At<Vec>(c,3760)=At<Vec>(c,4112);
}

// Leaves the top of a wall with a hop up and over the edge, facing along `inward`.
void TopOut(int c,Runner& r,Vec inward) {
  inward=Unit({inward.x,0,inward.z});
  if (Dot(inward,inward)<.5f) { Detach(c,r,false); return; }
  At<float>(c,436)=atan2f(inward.x,inward.z);
  Detach(c,r,false);
  Vec velocity=Vec{0,speed*kTopOutRise,0}+inward*(speed*kTopOutCarry);
  At<Vec>(c,4112)=velocity;At<Vec>(c,3760)=velocity;
}

int RunAnim(int c) {
  int holder=At<int>(c,4100), set=holder?At<int>(holder,4):0;
  if (!set) return -1;
  for (const char* name:{"sprint","run"}) {
    int id=reinterpret_cast<IdFn>(kAnimId)(name);
    if (id>=0 && reinterpret_cast<FindFn>(kFindEntry)(set,nullptr,id,0)) return id;
  }
  return -1;
}

void ChangeNormal(Runner& r, Vec n) {
  bool wallToWall=std::fabs(r.normal.y)<.65f && std::fabs(n.y)<.65f;
  Vec axis=Cross(r.normal,n);
  float cosine=std::clamp(Dot(r.normal,n),-1.0f,1.0f);
  auto transport=[&](Vec v) {
    return cosine>-0.95f ? Unit(v+Cross(axis,v)+Cross(axis,Cross(axis,v))*(1.0f/(1.0f+cosine))) : v;
  };
  r.forward=transport(r.forward); r.facing=transport(r.facing);
  r.steerForward=transport(r.steerForward); r.steerRight=transport(r.steerRight); r.normal=n;
  r.forward=Unit(Plane(r.forward,n)); r.facing=Unit(Plane(r.facing,n));
  r.steerForward=Unit(Plane(r.steerForward,n)); r.steerRight=Unit(Plane(r.steerRight,n));
  if (wallToWall) {
    Vec up=Unit(Plane({0,1,0},n));
    r.forward=Dot(r.forward,up)>=0?up:up*-1;
  }
}

// Reads the stick against the surface for a fresh push, with `resolved` - `stick` as the camera's ground heading.
void CaptureSteer(Runner& r,int16_t resolved,int16_t stick) {
  float yaw=static_cast<int16_t>(resolved-stick)*(6.283185307f/65536.0f);
  Vec forward{sinf(yaw),0,cosf(yaw)},right{sinf(yaw+1.570796327f),0,cosf(yaw+1.570796327f)};
  // The engine's handedness, measured from its own basis.
  float hand=Dot(Cross({0,1,0},right),forward)>=0?1.0f:-1.0f;
  Vec n=r.normal;
  if (std::fabs(n.y)<kFlatFacing) {
    // On a wall up is up the wall, and right is whichever way along it is right on screen.
    Vec up=Unit(Plane({0,1,0},n)),side=Cross(n,up);
    float across=Dot(side,right);
    if (std::fabs(across)>.2f) r.sideSign=across>0?1.0f:-1.0f;
    r.steerForward=up; r.steerRight=side*r.sideSign;
  } else {
    // On a floor the stick follows the camera, and on a ceiling forward mirrors.
    r.steerRight=Unit(Plane(right,n));
    r.steerForward=Cross(n,r.steerRight)*hand;
  }
  r.steerAngle=stick; r.steerHeld=true;
}

// Where the stick points on the current surface, from the frame kept since the push began.
Vec Steer(const Runner& r,int16_t stick) {
  float angle=stick*(6.283185307f/65536.0f);
  return Unit(r.steerForward*cosf(angle)+r.steerRight*sinf(angle));
}

struct Face { Vec normal{}; float distance=0; };

struct Contact {
  Face faces[16];                 // each distinct face near the body, for sliding along
  int count=0;
  Vec normal{};                   // every surface felt, blended by closeness
  Vec under{}, underNormal{};     // straight under the body
  Vec nearest{};
  float gap=0;                    // centre to the surface under it
  bool any=false, below=false, ahead=false, roofBeyond=false;
};

// Rays under, around and just past the body, blended into one surface to lean onto.
Contact Feel(int c,const Runner& r,Vec center,Vec travel) {
  Contact result;
  Vec n=r.normal,forward=Plane(travel,n);
  forward=Dot(forward,forward)>.01f?Unit(forward):Unit(Plane(r.forward,n));
  Vec side=Cross(n,forward),origin=center+n*kFeelLift,sum{};
  float best=1.0e9f;
  auto feel=[&](Vec from,Vec ray,float length,float weight,int kind) {
    Vec hit{},normal{};
    if (!Ray(c,from,ray*length,hit,normal)) return;
    if (float distance=Dot(center-hit,normal); distance>0) {
      int i=0;
      while (i<result.count && Dot(result.faces[i].normal,normal)<.97f) ++i;
      if (i<result.count) result.faces[i].distance=std::min(result.faces[i].distance,distance);
      else if (i<16) result.faces[result.count++]={normal,distance};
    }
    if (kind==4 || Dot(normal,n)<-.85f) return;
    float share=1.0f-std::clamp(Length(hit-from)/length,0.0f,1.0f);
    sum=sum+normal*(weight*share*share);
    result.any=true;
    if (kind==1 && Dot(normal,n)>.6f) { result.below=true; result.under=hit; result.underNormal=normal; result.gap=Dot(center-hit,n); }
    if (kind==2 && Dot(normal,n)>.6f) result.ahead=true;
    if (kind==3 && normal.y>.8f) result.roofBeyond=true;
    float distance=Length(hit-center);
    if (distance<best) { best=distance; result.nearest=hit; }
  };
  feel(origin,n*-1.0f,1.0f,2.0f,1);
  for (int k=0;k<8;++k) {
    float around=k*.785398163f;
    Vec flat=forward*cosf(around)+side*sinf(around);
    float weight=cosf(around)>.5f?1.5f:cosf(around)<-.5f?.4f:1.0f;
    for (float tilt:{.70f,1.22f})
      feel(origin,n*-cosf(tilt)+flat*sinf(tilt),kFeelReach,weight,k==0?2:0);
  }
  // Past an outside edge the surface is behind and below, so these start ahead and aim back under the body.
  for (float reach:{.3f,.6f})
    feel(origin+forward*reach,Unit(n*-.75f-forward*.66f),1.0f,1.5f,3);
  // Faces beside and over the body do not steer it, but they do stop it.
  feel(center,n,.5f,0,4);
  for (int k=0;k<8;++k) {
    float around=k*.785398163f;
    feel(center,n*.574f+(forward*cosf(around)+side*sinf(around))*.819f,.5f,0,4);
  }
  if (result.any && Dot(sum,sum)>1.0e-6f) result.normal=Unit(sum); else result.any=false;
  if (!result.below) result.gap=result.any?best:.12f;
  return result;
}

// False under a cornice or inside an arch, where a flat top is a shelf to run across, not a roof.
bool Sky(int c,Vec position) {
  Vec hit{},normal{};
  return !Ray(c,position,{0,kSky,0},hit,normal);
}

// A wall's top is a roof to hop onto when the sky is open and no further wall stands just behind the edge.
bool RoofEdge(int c,Vec position,Vec normal) {
  Vec inward=Unit({-normal.x,0,-normal.z}),hit{},n{};
  return Sky(c,position) && !Ray(c,position+Vec{0,.9f,0},inward*1.0f,hit,n);
}

// How near the body's centre can come to a face, the body being taller than it is wide.
float Keep(Vec normal) {
  return .11f*sqrtf(std::max(0.0f,1.0f-normal.y*normal.y))+.21f*std::fabs(normal.y);
}

// Takes out of a velocity what would press the body into the faces around it, as the engine stops dead between two.
Vec Slide(const Contact& felt,Vec wanted) {
  auto excess=[&](Vec v,int i) {
    const Face& face=felt.faces[i];
    return -Dot(v,face.normal)-std::max(0.0f,face.distance-Keep(face.normal))*kApproach;
  };
  auto worst=[&](Vec v,int skip) {
    int found=-1; float most=.02f;
    for (int i=0;i<felt.count;++i) if (i!=skip) if (float e=excess(v,i); e>most) { most=e; found=i; }
    return found;
  };
  int first=worst(wanted,-1);
  if (first<0) return wanted;
  Vec once=wanted+felt.faces[first].normal*excess(wanted,first);
  int second=worst(once,first);
  if (second<0) return once;
  Vec crease=Cross(felt.faces[first].normal,felt.faces[second].normal);
  if (Dot(crease,crease)<1.0e-4f) return {};
  crease=Unit(crease);
  Vec along=crease*Dot(crease,wanted);
  return worst(along,-1)<0?along:Vec{};
}

// The model starts a run upright, facing along `ahead`.
void ResetBody(Runner& r,Vec ahead) {
  r.bodyUp={0,1,0}; r.bodyFacing=ahead;
}

// Takes a short top in one fixed move up the face, over the edge and onto the top.
bool StartCrest(int c,Runner& r,Vec position,Vec face,Vec normal,Vec ahead) {
  auto convert=[](Vec v) { return ledgeroute::V{v.x,v.y,v.z}; };
  auto cast=[&](ledgeroute::V a,ledgeroute::V b,ledgeroute::V& h,ledgeroute::V& n) {
    Vec found{},surface{};
    bool blocked=Ray(c,{a.x,a.y,a.z},{b.x,b.y,b.z},found,surface);
    h=convert(found); n=convert(surface); return blocked;
  };
  flashobstacle::Crest found{};
  if (!flashobstacle::FindCrest(cast,convert(position),convert(face),convert(normal),RoofClearance(c)-.02f,kCrestRise,found)) return false;
  Vec flat=Unit({normal.x,0,normal.z});
  if (!r.active) {
    r.anim=RunAnim(c);
    if (r.anim<0) return false;
    reinterpret_cast<StateFn>(kChangeState)(c,nullptr,*reinterpret_cast<int*>(kClimbState));
    if (!InClimb(c)) return false;
    r.attachHeight=position.y;
    r.idle=0; r.unsupported=0; r.bypass=0; r.active=true;
    r.steerHeld=false; r.stall=0; r.progress=0; r.stallTries=0; r.lastPosition=position; r.sinceWall=1; r.blocked=0;
    ResetBody(r,ahead);
  }
  r.normal=flat; r.forward=Unit(Plane({0,1,0},flat)); r.facing=r.forward;
  r.ledge={}; r.ledge.points[0]=found.rise; r.ledge.points[1]=found.over; r.ledge.points[2]=found.land;
  r.ledge.next=0;
  r.crest=true; r.crestTime=0; r.crestInward=flat*-1.0f;
  At<uint16_t>(c,3692)=20; At<float>(c,3696)=0.3f;
  At<Vec>(c,1124)=flat; At<Vec>(c,1136)=face;
  return true;
}

void MoveCrest(int c,Runner& r,float moveSpeed,float dt) {
  Vec position=At<Vec>(c,4140);
  r.crestTime+=dt;
  auto v=ledgeroute::Velocity(r.ledge,{position.x,position.y,position.z},moveSpeed,dt);
  if (r.ledge.Active() && r.crestTime<=kCrestLimit) {
    // The model leans into the rise, then levels out over the top.
    if (r.ledge.next==0) { r.normal=r.crestInward*-1.0f; r.facing={0,1,0}; }
    else { r.normal={0,1,0}; r.facing=r.crestInward; }
    r.forward=r.facing;
    At<Vec>(c,3760)={v.x,v.y,v.z}; At<Vec>(c,4112)={v.x,v.y,v.z};
    At<float>(c,3772)=1; At<float>(c,4124)=1;
    At<Vec>(c,1124)=r.normal;
    return;
  }
  bool done=!r.ledge.Active() && !r.ledge.failed;
  Vec inward=r.crestInward;
  r.crest=false;
  if (done) { FinishRoof(c,r,inward,1.0f); r.cooldown=.1f; }
  else TopOut(c,r,inward);
}

void __cdecl OnLogic(int c) {
  if (!IsFlashName(c)) {
    for (auto& r:runners) if (r.character==c) { ReleaseTransform(c,r); r.active=false; }
    if (!climb::LedgeActive(c) && !(playercharacter::HumanSlot(c)>=0
        && (grapple::DoorContact(c) || grapple::DoorApproach(c))))
      climb::NativeLogic(c);
    return;
  }
  auto& r=Get(c);
  if (!IsFlash(c)) {
    if (r.active && InClimb(c)) Detach(c,r,false);
    else { ReleaseTransform(c,r); r.active=false; }
    return;
  }
  float dt=std::clamp(static_cast<float>(reinterpret_cast<TimeFn>(kFrameTime)()),0.0f,0.1f);
  r.cooldown=std::max(0.0f,r.cooldown-dt);
  if (r.active && !InClimb(c)) {
    r.active=false; r.crest=false; r.cooldown=0.35f;
    ReleaseTransform(c,r);
  }
  if (grapple::DoorContact(c) || grapple::DoorApproach(c)) {
    if (r.active) Detach(c,r,false);
    return;
  }
  if (r.active) {
    if (!flashroll::Active(c) && reinterpret_cast<TestFn>(kJumpPressed)(c)) { Detach(c,r,true); return; }
    At<uint16_t>(c,3692)=20; At<float>(c,3696)=0.3f;
    return;
  }
  if (r.cooldown>0 || grapple::Occupied(c)) return;
  int input=At<int>(c,1992);
  bool pushing=input && At<float>(input,48)>0.1f;
  if (!InClimb(c) && !flashroll::Active(c) && !reinterpret_cast<TestFn>(kMayClimb)(c)) {
    return;
  }
  if (!pushing) return;
  float yaw=At<float>(c,436);
  Vec ahead{sinf(yaw),0,cosf(yaw)}, hit{}, normal{};
  Vec position=At<Vec>(c,4140);
  if (!Ray(c,position+Vec{0,0.25f,0},ahead*1.2f,hit,normal)) return;
  if (fabsf(normal.y)>0.45f || Dot(ahead,normal)>-0.6f) return;
  if (StartCrest(c,r,position,hit,normal,ahead)) return;
  Vec upperHit{},upperNormal{};
  float height=2.0f*(RoofClearance(c)-.02f);
  bool tall=Ray(c,position+Vec{0,std::max(1.2f,2.0f*height),0},ahead*1.2f,upperHit,upperNormal)
      && fabsf(upperNormal.y)<=.5f && Dot(normal,upperNormal)>=.7f;
  // A short wall under an overhang has no top to run up onto, so it is run like any other.
  bool tucked=!tall && !Sky(c,position) && Ray(c,position+Vec{0,height*.5f+.1f,0},ahead*1.2f,upperHit,upperNormal)
      && fabsf(upperNormal.y)<=.5f && Dot(normal,upperNormal)>=.7f;
  if (!tall && !tucked) return;
  r.anim=RunAnim(c);
  if (r.anim<0) return;
  r.attachHeight=position.y;
  reinterpret_cast<StateFn>(kChangeState)(c,nullptr,*reinterpret_cast<int*>(kClimbState));
  if (!InClimb(c)) return;
  r.normal=normal; r.forward=Unit(Plane({0,1,0},normal)); r.facing=r.forward;
  r.idle=0; r.unsupported=0; r.bypass=0; r.active=true; r.ledge={};
  r.steerHeld=false; r.stall=0; r.progress=0; r.stallTries=0; r.lastPosition=position; r.sinceWall=1; r.blocked=0;
  ResetBody(r,ahead);
  At<uint16_t>(c,3692)=20; At<float>(c,3696)=0.3f;
  At<Vec>(c,1124)=normal; At<Vec>(c,1136)=hit;
}

// Flash never hangs: the hang logic is skipped for him whether or not a run is active.
void __cdecl OnHang(int c) {
  if (IsFlashName(c)) return;
  if (climb::TryLedge(c)) return;
  reinterpret_cast<LogicFn>(kHangLogic)(c);
}

int __cdecl OnMove(int c,int16_t angle,int a3,int a4,float* limits) {
  auto* r=Find(c);
  if (!r || !r->active || !IsFlash(c)) {
    int result=reinterpret_cast<MoveFn>(kClimbMove)(c,climb::MoveAngle(c,angle),a3,a4,limits);
    climb::ScaleNativeMove(c);
    climb::MoveLedge(c);
    return result;
  }
  float moveSpeed=flashroll::Speed(c,speed);
  bool rolling=flashroll::Active(c);
  float dt=std::clamp(static_cast<float>(reinterpret_cast<TimeFn>(kFrameTime)()),0.0f,0.1f);
  if (r->crest) { MoveCrest(c,*r,moveSpeed,dt); return 7; }
  int input=At<int>(c,1992);
  float amount=input?std::clamp(At<float>(input,48),0.0f,1.0f):0;
  r->idle=amount>0.1f || rolling?0:r->idle+dt;
  if (r->idle>0.2f) { Detach(c,*r,false); return 7; }
  int16_t rawAngle=input?At<int16_t>(input,42):0;
  bool pushing=amount>.1f;
  // A held stick keeps its frame as surfaces and the camera change, until a fresh push or a turn past 45 degrees.
  if (!pushing) r->steerHeld=false;
  else if (!r->steerHeld || std::abs(static_cast<int16_t>(rawAngle-r->steerAngle))>0x2000) CaptureSteer(*r,angle,rawAngle);
  if (pushing && std::fabs(r->normal.y)<kFlatFacing) {
    // Transport round several surfaces twists the stick's up, so a wall pulls it back to its own.
    Vec up=Unit(Plane({0,1,0},r->normal));
    if (float along=Dot(r->steerForward,up); std::fabs(along)>.5f) {
      float handed=Dot(Cross(r->normal,r->steerForward),r->steerRight)>=0?1.0f:-1.0f;
      Vec target=along>0?up:up*-1.0f;
      r->steerForward=Unit(r->steerForward+(target-r->steerForward)*std::min(1.0f,8.0f*dt));
      r->steerRight=Cross(r->normal,r->steerForward)*handed;
    }
  }
  auto heading=[&] { return pushing?Steer(*r,rawAngle):r->facing; };
  Vec direction=heading();
  if (rolling) amount=1.0f;
  Vec position=At<Vec>(c,4140);
  auto convert=[](Vec v) { return ledgeroute::V{v.x,v.y,v.z}; };
  auto cast=[&](ledgeroute::V a,ledgeroute::V b,ledgeroute::V& h,ledgeroute::V& n) {
    Vec hit{},normal{};
    bool found=Ray(c,{a.x,a.y,a.z},{b.x,b.y,b.z},hit,normal);
    h=convert(hit); n=convert(normal); return found;
  };
  if (!rolling && amount>.1f && direction.y>.4f && std::fabs(r->normal.y)<.65f
      && position.y-r->attachHeight<1.2f) {
    ledgeroute::V top{};
    if (flashobstacle::LowTop(cast,convert(position),convert(r->normal),RoofClearance(c)-.02f,top)) {
      Vec face{},faceNormal{};
      if (!Ray(c,position,r->normal*-1.0f,face,faceNormal)) face=position-r->normal*.15f;
      if (StartCrest(c,*r,position,face,r->normal,r->facing)) return 7;
    }
  }
  Contact felt=Feel(c,*r,position,direction);
  r->unsupported=felt.any?0:r->unsupported+dt;
  bool wall=std::fabs(r->normal.y)<.65f;
  if (wall) { r->wallNormal=r->normal; r->sinceWall=0; } else r->sinceWall+=dt;
  // A wall that ends at a roof is left with the hop, not run round.
  if (pushing && wall && direction.y>.4f && !felt.ahead && felt.roofBeyond && RoofEdge(c,position,r->normal)) {
    TopOut(c,*r,r->normal*-1.0f);return 7;
  }
  if (r->unsupported>0.15f) {
    // Off the end of a wall, or off the lip of an overhang just above one, he goes up and over.
    bool overhang=r->normal.y<-.3f && r->sinceWall<.6f;
    bool top=(wall && r->facing.y>.4f) || overhang;
    if (top) TopOut(c,*r,(overhang?r->wallNormal:r->normal)*-1.0f); else Detach(c,*r,false);
    return 7;
  }
  if (felt.any) {
    float blend=std::min(1.0f,(felt.below?kTurnRate:kEdgeRate)*dt);
    Vec target=r->normal+(felt.normal-r->normal)*blend;
    if (Dot(target,target)>.01f && Dot(Unit(target),r->normal)<.99999f) ChangeNormal(*r,Unit(target));
  }
  direction=heading();
  if (amount>0.1f) r->facing=direction;
  if (felt.below && RoofReady(c,r->normal,felt.underNormal,felt.under) && Sky(c,position)) {
    FinishRoof(c,*r,direction,amount);return 7;
  }
  float distance=felt.gap;
  // Pushing without moving means the body is against something the rays did not see.
  float moved=Length(position-r->lastPosition);
  r->lastPosition=position;
  bool jammed=amount>.1f && moved<amount*moveSpeed*dt*.25f;
  r->stall=jammed?r->stall+dt:0;
  r->progress=jammed?0:r->progress+dt;
  if (r->progress>.4f) r->stallTries=0;
  r->bypass=std::max(0.0f,r->bypass-dt);
  if (r->stall>kStallTime) {
    r->stall=0;
    if (r->stallTries++<1) {
      // Read the stick again on the turned surface.
      r->steerHeld=false;
    } else {
      bool top=wall && r->facing.y>.4f;
      if (top) TopOut(c,*r,r->normal*-1.0f); else Detach(c,*r,true);
      return 7;
    }
  }
  float pace=amount*moveSpeed*(felt.below?1.0f:.6f);   // rounding an edge takes a slower pace to hold
  auto drive=[&] {
    float desired=r->bypass>0?r->clearance:0.12f;
    if (felt.below && (felt.underNormal.y>.8f || felt.underNormal.y<-.6f)) desired=std::max(desired,RoofClearance(c));
    float correction=felt.any?std::clamp((desired-distance)*12.0f,-3.0f,5.0f):0;
    return Slide(felt,direction*pace+r->normal*correction);
  };
  Vec velocity=drive();
  float kept=pace>.01f?Length(velocity)/pace:1.0f;
  r->blocked=pushing && kept<.35f?r->blocked+dt:0;
  if (r->blocked>.1f) {
    // Still blocked after the lean, so rise a little off the surface to pass over.
    r->clearance=std::min(std::max(distance,.12f)+kLift,.5f); r->bypass=.25f;
    velocity=drive();
  } else if (pushing && kept>=.35f && kept<.8f) velocity=velocity*(.8f/kept);
  At<Vec>(c,3760)=velocity; At<Vec>(c,4112)=velocity;
  At<float>(c,3772)=1; At<float>(c,4124)=1;
  At<Vec>(c,1124)=r->normal; if (felt.any) At<Vec>(c,1136)=felt.below?felt.under:felt.nearest;
  return 7;
}
}

bool Active(int c) { auto* r=Find(c); return enabled && r && r->active && InClimb(c) && IsFlash(c); }
bool Frame(int c,float* normal,float* forward) {
  if (!Active(c)) return false;
  auto* r=Find(c);
  // A run-up is over before the camera could settle on the wall.
  if (r->crest) return false;
  std::memcpy(normal,&r->normal,sizeof(Vec));
  std::memcpy(forward,&r->forward,sizeof(Vec));
  return true;
}
void BeforeSync(int c) {
  if (!Active(c)) return;
  auto* r=Find(c);
  int anim=flashroll::WallAnim(c,r->anim);
  if (At<int16_t>(c,1258)!=anim) reinterpret_cast<RequestFn>(kRequest)(c,nullptr,anim,0);
}
void AfterSync(int c) {
  if (!Active(c)) return;
  auto* r=Find(c);
  if (!r->ownsTransform) {
    r->previousOwnTransform=(At<uint32_t>(c,132)&kOwnTransform)!=0;
    r->ownsTransform=true;
  }
  At<uint32_t>(c,132)|=kOwnTransform;
  // The model eases onto each new surface instead of snapping to it.
  float dt=std::clamp(static_cast<float>(reinterpret_cast<TimeFn>(kFrameTime)()),0.0f,0.1f);
  float blend=1.0f-expf(-kBodyRate*dt);
  Vec up=Unit(r->bodyUp+(r->normal-r->bodyUp)*blend);
  if (Dot(up,up)<.5f) up=r->normal;
  Vec facing=Plane(r->bodyFacing+(r->facing-r->bodyFacing)*blend,up);
  if (Dot(facing,facing)<.01f) facing=Plane(r->facing,up);
  if (Dot(facing,facing)<.01f) facing=Plane(r->forward,up);
  r->bodyUp=up; r->bodyFacing=Unit(facing);
  Orient(c,r->bodyUp,r->bodyFacing);
}
void Install(int speedTenths) {
  speed=std::clamp(speedTenths/10.0f,1.0f,15.0f);
  uintptr_t target=reinterpret_cast<uintptr_t>(&OnMove);
  bool move=hook::Patch(0xAC07BB,{0x60,0x5F,0x8F,0},
      {static_cast<BYTE>(target),static_cast<BYTE>(target>>8),static_cast<BYTE>(target>>16),static_cast<BYTE>(target>>24)});
  bool first=hook::Call(0xB1BA5A,climb::LogicTarget(),reinterpret_cast<void*>(&OnLogic));
  bool second=hook::Call(0xB1DA1A,climb::LogicTarget(),reinterpret_cast<void*>(&OnLogic));
  bool hang=hook::Call(kHangLogicSite,reinterpret_cast<void*>(kHangLogic),reinterpret_cast<void*>(&OnHang));
  enabled=move && first && second && hang;
  if (!enabled) glideanim::Note("surface run: hook mismatch; disabled");
}
}

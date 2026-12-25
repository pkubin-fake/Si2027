#pragma once
#include "meleepose.h"

namespace fps::visual::foreground {
// Camera-space reference poses for the equipped asset. Position is the
// prop socket, not a wrist pivot. The wrist is derived from the bind pose.
struct Pose {
    QVector3D origin;
    QQuaternion orientation;
    QVector3D sleeve; // direction towards elbow, length = influence on guard
    float withdraw;  // independent off-hand track
};
struct Sample { double time; Pose pose; };

inline Pose blend(const Pose &a, const Pose &b, float w) {
    return {a.origin*(1-w)+b.origin*w,QQuaternion::slerp(a.orientation,b.orientation,w),
            a.sleeve*(1-w)+b.sleeve*w,a.withdraw*(1-w)+b.withdraw*w};
}
template<size_t N>
inline Pose sample(const std::array<Sample,N> &keys,double time) {
    // All tracks share knots. Unwrap adjacent unit quaternions before
    // component Hermite interpolation, then project back to the unit sphere.
    std::array<melee_detail::Key,N> position,vector,other,sleeve;
    QQuaternion prev;
    for (size_t i=0;i<N;++i) {
        const auto &p=keys[i].pose;
        auto q=p.orientation.normalized();
        if(i && QQuaternion::dotProduct(q,prev)<0) q=-q;
        prev=q;
        const double t=keys[i].time;
        position[i]={t,p.origin};
        vector[i]={t,q.vector()};
        other[i]={t,{q.scalar(),p.withdraw,0}};
        sleeve[i]={t,p.sleeve};
    }
    using melee_detail::curve;
    const auto values=curve(other,time);
    // Qt can skip normalization near unit length. Normalize explicitly so
    // re-sampling an interrupted curve preserves its orientation exactly.
    const QQuaternion rotation(values.x(),curve(vector,time));
    return {curve(position,time),rotation/rotation.length(),
            curve(sleeve,time),values.y()};
}
inline Pose guard() {
    return {QVector3D(.181f,-.099f,-.293f)*.63f,
            QQuaternion(.88f,.4237f,.1756f,-.1233f).normalized(),{},0};
}
// The two clips share one endpoint beyond the top-right corner. Keep
// the wrist, cuff and accessory together as the camera crops them.
inline Pose outside() {
    return {{.475f,.298f,-.235f},QQuaternion(.76f,.19f,-.174f,-.595f).normalized(),
            {.31f,-.76f,.56f},1};
}
inline Pose settle(float weight) {
    // Use the same eased weight as the replicated entry. Six or more
    // frames can pass before another click arrives during the return.
    // Turn beyond the right edge, then come back low, away from centre.
    const std::array<Sample,5> keys{{
        {0,guard()},
        {.20,{{.180f,-.093f,-.193f},{.918f,.353f,.14f,-.04f},{.14f,-.20f,.18f},.25f}},
        {.44,{{.313f,-.069f,-.209f},{.926f,.327f,.074f,-.18f},{.31f,-.41f,.36f},.76f}},
        {.78,{{.458f,.134f,-.222f},{.837f,.265f,-.12f,-.464f},{.35f,-.65f,.52f},1}},
        {1,outside()}
    }};
    return sample(keys,weight);
}
// A finite, damped pulse sampled from the animation clock. Its value
// and first derivative vanish at both ends, even at low render rates.
inline float accent(double elapsed,double duration) {
    if(!(elapsed>0 && elapsed<duration)) return 0;
    const float x=float(elapsed/duration);
    const float decay=1.f-x;
    return std::sin(2.f*3.14159265f*x)*decay*decay*meleeEase(x*9.f);
}
inline QVector3D cameraAccent(double seconds) {
    const double t=seconds-creedThirdPauseStart();
    const float kick=accent(t,.148);
    return {.0034f*kick,-.010f*kick,0};
}
inline QVector3D sleeveAccent(double seconds) {
    const double t=seconds-creedThirdPauseStart()-.012;
    return QVector3D(-.055f,-.085f,-.025f)*accent(t,.175);
}
inline Pose action(int stage,double seconds,bool active,float entry) {
    const auto idle=guard();
    if(!active || stage<0 || stage>2 || !std::isfinite(seconds) || seconds<0) return idle;
    // Keep the silhouette keys in clip time. The release window and
    // delayed-input blend use the shared session clock.
    const double elapsed=seconds;
    const double scale=meleeClipScale(stage);
    seconds/=scale;
    const Pose high=outside();
    const Pose forward={{.0395f,-.0183f,-.2707f},{.7359f,.1434f,-.1724f,.6389f},{.606f,-.687f,.402f},1};
    // A second depth key carries the silhouette past the middle reference.
    // Briefly settle at maximum extension before the return arc.
    const Pose deep={{-.032f,.002f,-.394f},{.71f,.126f,-.206f,.66f},{.62f,-.586f,.52f},1};
    const Pose rising={{.0966f,.0378f,-.2841f},{.8223f,.2984f,-.054f,-.4816f},{-.09f,-.88f,.47f},1};
    const Pose across={{-.058f,-.0516f,-.2856f},{.5542f,.3646f,-.0278f,.7478f},{.73f,-.53f,.43f},1};
    entry=std::clamp(entry,0.f,1.f);
    if(stage==0) {
        // Retreat towards the lens, then settle for the same interval as
        // the character rig. Keep both the palm and prop inside the near plane.
        const Pose anticipation={{.112f,-.044f,-.128f},{.947f,.30f,.06f,.094f},{.34f,-.31f,.24f},.73f};
        const std::array<Sample,13> keys{{
            {0,idle},
            {.040,{{.119f,-.080f,-.158f},{.92f,.366f,.124f,-.036f},{.145f,-.14f,.16f},.26f}},
            {creedFirstCoilStart()/scale,anticipation},
            {creedFirstCoilEnd()/scale,anticipation},
            {.147,{{.122f,-.022f,-.172f},{.861f,.208f,-.054f,.46f},{.481f,-.61f,.46f},.96f}},
            {.18,forward},
            {.216,deep},
            {.242,deep},
            {.276,{{-.006f,-.012f,-.348f},{.737f,.16f,-.166f,.635f},{.65f,-.57f,.505f},1}},
            {.304,{{-.009f,-.032f,-.336f},{.76f,.19f,-.132f,.604f},{.65f,-.56f,.50f},.98f}},
            {.341,{{.027f,-.078f,-.262f},{.86f,.263f,-.08f,.406f},{.59f,-.49f,.46f},.84f}},
            {.406,{{.095f,-.091f,-.201f},{.913f,.364f,.134f,-.05f},{.14f,-.18f,.18f},.27f}},
            {meleeDuration(0)/scale,idle}
        }};
        if(entry<=0) return sample(keys,seconds);
        return blend(settle(entry),sample(keys,seconds),meleeEase(float(seconds/.115)));
    }
    if(stage==1) {
        const std::array<Sample,10> keys{{
            {0,idle},
            {.048,{{-.012f,-.093f,-.213f},{.85f,.45f,.11f,-.241f},{.13f,-.30f,.22f},.4f}},
            {.093,{{-.154f,-.124f,-.238f},{.76f,.48f,.041f,-.44f},{.32f,-.64f,.55f},.95f}},
            {.122,{{-.202f,-.110f,-.246f},{.765f,.42f,.018f,-.49f},{.39f,-.72f,.59f},1}},
            {.168,{{-.085f,-.059f,-.285f},{.803f,.35f,-.039f,-.477f},{.24f,-.82f,.53f},1}},
            {.216,rising},
            {.268,{{.242f,.098f,-.271f},{.80f,.256f,-.085f,-.541f},{-.13f,-.91f,.41f},1}},
            {.329,{{.304f,.137f,-.264f},{.757f,.21f,-.158f,-.596f},{.08f,-.91f,.42f},1}},
            {.408,{{.371f,.189f,-.252f},{.754f,.202f,-.165f,-.605f},{.24f,-.83f,.50f},1}},
            {meleeDuration(1)/scale,high}
        }};
        if(elapsed >= meleeDuration(1)) return settle(float(meleeReturnWeight(elapsed)));
        return sample(keys,seconds);
    }
    const std::array<Sample,13> keys{{
        {0,high},
        {.063,{{.352f,.185f,-.25f},{.89f,.25f,-.22f,-.31f},{.33f,-.77f,.52f},1}},
        {.119,{{.286f,.134f,-.267f},{.896f,.362f,-.229f,.145f},{.27f,-.76f,.59f},1}},
        {.173,{{.239f,.098f,-.274f},{.76f,.38f,-.135f,.515f},{.32f,-.71f,.64f},1}},
        {.215,{{.157f,.051f,-.286f},{.664f,.383f,-.099f,.633f},{.48f,-.61f,.63f},1}},
        {.252,{{.021f,-.013f,-.295f},{.592f,.365f,-.054f,.715f},{.67f,-.47f,.57f},1}},
        {creedThirdPauseStart()/scale,across},
        {creedThirdPauseEnd()/scale,across},
        {.449,{{-.192f,-.086f,-.256f},{.49f,.374f,.048f,.789f},{.81f,-.34f,.48f},1}},
        {.502,{{-.279f,-.11f,-.249f},{.534f,.444f,.173f,.701f},{.83f,-.32f,.46f},1}},
        {.562,{{-.132f,-.146f,-.239f},{.815f,.48f,.203f,.246f},{.54f,-.36f,.48f},.76f}},
        {.632,{{.083f,-.092f,-.201f},{.884f,.421f,.174f,-.104f},{.11f,-.14f,.13f},.22f}},
        {meleeDuration(2)/scale,idle}
    }};
    // If a late press interrupted the return, start at the exact rendered
    // pose. Route the hand around the edge before rejoining the main clip.
    if(entry<1 && seconds<.215) {
        const auto start=settle(entry);
        const float follow=meleeEase(entry);
        auto late=keys;
        late[0].pose=start;
        late[1].time=.084;
        late[1].pose=blend({{.362f,.169f,-.244f},{.89f,.25f,-.22f,-.31f},{.33f,-.77f,.52f},1},
                           sample(keys,.084),follow);
        late[2].pose=blend({{.319f,.158f,-.260f},{.896f,.362f,-.229f,.145f},{.27f,-.76f,.59f},1},
                           keys[2].pose,follow);
        return sample(late,seconds);
    }
    return sample(keys,seconds);
}
} // namespace fps::visual::foreground

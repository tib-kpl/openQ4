#ifndef OPENQ4_LIGHT_PROFILE_GLSL
#define OPENQ4_LIGHT_PROFILE_GLSL
// Photometric light profiles (openQ4LightProfile). The profile of a point light
// is a latitude-longitude image: a lit point finds its value by the direction
// from the middle of the light's volume, not by the planes, and the falloff by
// the distance from it. Both are taken in the light's unit box, as
// LightProfile_PointImageUV (LightProfileCore.h) has it, and nothing outside
// the box's inscribed ellipsoid is lit. A projected light's profile is an
// ordinary projection image and needs none of this.
//
// box is 2 * ( S / Q, T / Q, falloff ) - 1.
vec2 LightProfileImageUV(vec3 box) {
    float around = (box.x != 0.0 || box.y != 0.0) ? atan(box.y, box.x) : 0.0;
    float down = atan(length(box.xy), -box.z);
    return vec2(around * 0.15915494309 + 0.5, down * 0.31830988618) * 0.99609375 + 0.001953125;
}
#endif

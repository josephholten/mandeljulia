// The orbit map of an MJ_ORBIT4 program (orbit4.glsl), chosen by its define, and the types of
// z (ZVEC) and of its Jacobian with respect to the world point (ZMAT). A new algebra is a file
// like algebra_quaternion.glsl, a line here and its entry in gpu/shader_source.hpp.
#ifdef MJ_PAIR
#define ZVEC vec2
#define ZMAT mat4x2
#include "algebra_pair.glsl"
#else
#define ZVEC vec4
#define ZMAT mat4
#endif
#ifdef MJ_QUATERNION
#include "algebra_quaternion.glsl"
#endif
#ifdef MJ_BICOMPLEX
#include "algebra_bicomplex.glsl"
#endif
#ifdef MJ_BRISTORBROT
#include "algebra_bristorbrot.glsl"
#endif

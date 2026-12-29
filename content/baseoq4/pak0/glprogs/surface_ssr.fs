#version 130

// Screen-space reflections over the surface buffer (REN-23). The marked lines
// are Vulkan/shaders/surface_ssr.glsl; draw_surfacebuffer.cpp compiles one
// program per pass by defining SURFACE_SSR_MODE after the version line.

#define SURFACE_SSR_TRACE 0
#define SURFACE_SSR_TEMPORAL 1
#define SURFACE_SSR_FILTER 2
#define SURFACE_SSR_COMPOSITE 3
#ifndef SURFACE_SSR_MODE
#define SURFACE_SSR_MODE SURFACE_SSR_COMPOSITE
#endif

uniform sampler2D LinearDepth;
uniform sampler2D SurfaceMap;
uniform sampler2D SceneColor;
uniform samplerCube RoomCube;
uniform sampler2D Reflection;
uniform sampler2D ReflectionInfo;
uniform sampler2D DecalMask;
uniform sampler2D History;
uniform sampler2D HistoryInfo;

uniform vec4 projection;
uniform vec4 viewInfo;
uniform vec4 sourceInfo;
uniform vec4 sceneInfo;
uniform vec4 march;
uniform vec4 material;
uniform vec4 frameInfo;
uniform vec4 passInfo;
uniform vec4 viewToWorld0, viewToWorld1, viewToWorld2;
uniform vec4 reproject0, reproject1, reproject2;
uniform vec4 previousProjection;

#if SURFACE_SSR_MODE == SURFACE_SSR_TRACE || SURFACE_SSR_MODE == SURFACE_SSR_TEMPORAL
#define SURFACE_SSR_OUT gl_FragData[0]
#define SURFACE_SSR_OUT_INFO gl_FragData[1]
#else
#define SURFACE_SSR_OUT gl_FragColor
#endif
#define SURFACE_SSR_SKIP discard

// [surface-ssr-body]
const float kNearPlane = 1.0;
const float kWetRoughness = 0.2;

vec2 EncodeOctahedral( vec3 n ) {
	vec3 a = abs( n );
	vec2 e = n.xy / max( a.x + a.y + a.z, 1.0e-12 );
	if ( n.z < 0.0 ) {
		e = ( vec2( 1.0 ) - abs( e.yx ) ) * vec2( e.x >= 0.0 ? 1.0 : -1.0, e.y >= 0.0 ? 1.0 : -1.0 );
	}
	return e;
}

vec3 DecodeOctahedral( vec2 e ) {
	vec3 v = vec3( e, 1.0 - abs( e.x ) - abs( e.y ) );
	float fold = max( -v.z, 0.0 );
	v.x += v.x >= 0.0 ? -fold : fold;
	v.y += v.y >= 0.0 ? -fold : fold;
	return normalize( v );
}

vec3 SafeNormal( vec3 v, vec3 fallback ) {
	float lengthSq = dot( v, v );
	return lengthSq > 1.0e-12 ? v * inversesqrt( lengthSq ) : fallback;
}

float ViewDepthAt( ivec2 pixel ) {
	return texelFetch( LinearDepth, pixel, 0 ).x;
}

// Eye-space position of a point given in view pixels.
vec3 ViewPosition( vec2 position, float viewDepth ) {
	vec2 ndc = position / viewInfo.xy * 2.0 - 1.0;
	return vec3( viewDepth * ( ndc + projection.zw ) * projection.xy, -viewDepth );
}

// The view pixel a reflection texel stands for.
ivec2 ReflectionPixel( ivec2 texel ) {
	return min( texel * int( sourceInfo.w ), ivec2( viewInfo.xy ) - 1 );
}

// How the view depth changes from this pixel to the next one right and up,
// from the closer neighbour on each axis; zero beside nothing.
float AxisSlope( float centre, float before, float after ) {
	float back = before > 0.0 ? centre - before : 1.0e30;
	float ahead = after > 0.0 ? after - centre : 1.0e30;
	float slope = abs( back ) < abs( ahead ) ? back : ahead;
	return abs( slope ) < 1.0e29 ? clamp( slope, -1024.0, 1024.0 ) : 0.0;
}

vec2 DepthSlope( ivec2 pixel, float viewDepth ) {
	ivec2 last = ivec2( viewInfo.xy ) - 1;
	float left = pixel.x > 0 ? ViewDepthAt( pixel - ivec2( 1, 0 ) ) : -1.0;
	float right = pixel.x < last.x ? ViewDepthAt( pixel + ivec2( 1, 0 ) ) : -1.0;
	float down = pixel.y > 0 ? ViewDepthAt( pixel - ivec2( 0, 1 ) ) : -1.0;
	float up = pixel.y < last.y ? ViewDepthAt( pixel + ivec2( 0, 1 ) ) : -1.0;
	return vec2( AxisSlope( viewDepth, left, right ), AxisSlope( viewDepth, down, up ) );
}

#if SURFACE_SSR_MODE != SURFACE_SSR_FILTER

vec4 SurfaceAt( ivec2 pixel ) {
	ivec2 source = pixel + ivec2( sourceInfo.xy );
	if ( sourceInfo.z > 0.5 ) {
		source.y = int( sourceInfo.z ) - 1 - source.y;
	}
	return texelFetch( SurfaceMap, source, 0 );
}

float SurfaceKind( vec4 surface ) {
	return floor( surface.w + 0.125 );
}

#endif
#if SURFACE_SSR_MODE == SURFACE_SSR_TRACE || SURFACE_SSR_MODE == SURFACE_SSR_COMPOSITE

// The normal of the plane the depth buffer shows at a pixel.
vec3 PlaneNormal( ivec2 pixel, float viewDepth, vec2 slope ) {
	vec2 centre = vec2( pixel ) + 0.5;
	vec3 position = ViewPosition( centre, viewDepth );
	vec3 right = ViewPosition( centre + vec2( 1.0, 0.0 ), max( viewDepth + slope.x, 0.01 ) );
	vec3 up = ViewPosition( centre + vec2( 0.0, 1.0 ), max( viewDepth + slope.y, 0.01 ) );
	vec3 normal = SafeNormal( cross( right - position, up - position ), vec3( 0.0, 0.0, 1.0 ) );
	return dot( normal, position ) > 0.0 ? -normal : normal;
}

struct Reflector {
	float viewDepth;
	vec3 position;
	vec2 slope;
	vec3 plane;			// of the geometry
	vec3 normal;		// with its bump map
	float roughness;
	float metalness;
	float wet;			// liquid blood over the surface
	float matte;		// a burn or crater that took its polish
};

// The surface a view pixel shows; false where nothing reflects: sky, the view
// weapon and everything as rough as material.y.
bool ReadReflector( ivec2 pixel, out Reflector surface ) {
	vec4 texel = SurfaceAt( pixel );
	float kind = SurfaceKind( texel );
	surface.viewDepth = ViewDepthAt( pixel );
	surface.position = vec3( 0.0 );
	surface.slope = vec2( 0.0 );
	surface.plane = vec3( 0.0, 0.0, 1.0 );
	surface.normal = surface.plane;
	surface.roughness = texel.z;
	surface.metalness = clamp( ( texel.w - kind ) * 2.0, 0.0, 1.0 );
	surface.wet = 0.0;
	surface.matte = 0.0;
	if ( kind < 0.5 || kind > 2.5 || !( surface.viewDepth > 0.0 ) ) {
		return false;
	}
	vec2 relief = vec2( 0.0 );
	if ( sceneInfo.z != 0.0 ) {
		ivec2 source = pixel + ivec2( sourceInfo.xy * sceneInfo.w );
		if ( sceneInfo.z < 0.0 ) {
			source.y = int( -sceneInfo.z ) - 1 - source.y;
		}
		vec4 decal = texelFetch( DecalMask, source, 0 );
		if ( decal.a > 0.004 ) {
			float signedClass = ( decal.r * 255.0 - 128.0 ) / 127.0;
			surface.wet = clamp( signedClass, 0.0, 1.0 );
			surface.matte = clamp( -signedClass, 0.0, 1.0 );
			relief = ( decal.gb * 255.0 - 128.0 ) * ( 0.30 * surface.wet / 127.0 );
			surface.roughness = mix( surface.roughness, kWetRoughness, surface.wet );
			surface.metalness *= 1.0 - surface.wet;
		}
	}
	if ( surface.roughness >= material.y || surface.matte > 0.95 ) {
		return false;
	}
	surface.position = ViewPosition( vec2( pixel ) + 0.5, surface.viewDepth );
	surface.slope = DepthSlope( pixel, surface.viewDepth );
	surface.plane = PlaneNormal( pixel, surface.viewDepth, surface.slope );
	vec3 normal = DecodeOctahedral( texel.xy );
	if ( frameInfo.w > 0.5 && dot( normal, surface.plane ) <= 0.0 ) {
		// The buffer kept its own depth at pixel centres: at a silhouette it
		// can hold the other surface.
		normal = surface.plane;
	}
	if ( surface.wet > 0.0 ) {
		vec3 up = abs( surface.plane.y ) < 0.9 ? vec3( 0.0, 1.0, 0.0 ) : vec3( 1.0, 0.0, 0.0 );
		vec3 across = normalize( cross( up, surface.plane ) );
		vec3 pooled = normalize( surface.plane + across * relief.x + cross( surface.plane, across ) * relief.y );
		normal = SafeNormal( mix( normal, pooled, surface.wet ), surface.plane );
	}
	vec3 view = normalize( -surface.position );
	float facing = dot( normal, view );
	surface.normal = facing < 0.02 ? normalize( normal + view * ( 0.02 - facing ) ) : normal;
	return true;
}

#endif
#if SURFACE_SSR_MODE == SURFACE_SSR_TRACE

// The ordered-dither index (0..15) of a texel: neighbours start their steps at
// different offsets, so what one misses another finds.
float Bayer2( ivec2 cell ) {
	return 2.0 * abs( float( cell.x - cell.y ) ) + float( cell.y );
}

float PatternIndex( ivec2 texel ) {
	return 4.0 * Bayer2( texel & 1 ) + Bayer2( ( texel >> 1 ) & 1 );
}

// Where an eye-space position is on screen, in view pixels, and the reciprocal
// of its depth: both change linearly along a ray's image.
vec3 ScreenPosition( vec3 position ) {
	float inverse = -1.0 / position.z;
	vec2 ndc = position.xy * inverse / projection.xy - projection.zw;
	return vec3( ( ndc * 0.5 + 0.5 ) * viewInfo.xy, inverse );
}

// How deep behind its visible side a surface is taken to be solid.
float Thickness( float viewDepth ) {
	return max( 4.0, viewDepth * 0.02 );
}

// Follows a ray until it passes behind a surface of the depth pyramid. Steps
// grow along the way and read the level as wide as they are; a crossing is then
// halved down on the full-size depth. Returns the pixel hit, the distance to
// it, and how far it can be trusted: 0 for none.
vec4 March( ivec2 texel, Reflector surface, vec3 direction ) {
	vec4 none = vec4( 0.0 );
	float clearance = 0.25 + surface.viewDepth * 0.002;
	vec3 start = surface.position + surface.plane * clearance;
	float reach = march.x;
	if ( start.z > -kNearPlane ) {
		return none;
	}
	if ( start.z + direction.z * reach > -kNearPlane ) {
		reach = ( -kNearPlane - start.z ) / direction.z;
	}
	vec3 from = ScreenPosition( start );
	vec3 to = ScreenPosition( start + direction * reach );
	vec2 delta = to.xy - from.xy;
	vec2 heading = vec2( delta.x < 0.0 ? -1.0 : 1.0, delta.y < 0.0 ? -1.0 : 1.0 );
	vec2 border = mix( vec2( 0.5 ), viewInfo.xy - 0.5, heading * 0.5 + 0.5 );
	vec2 share = ( border - from.xy ) * heading / max( abs( delta ), vec2( 1.0e-4 ) );
	float leave = clamp( min( share.x, share.y ), 0.0, 1.0 );
	float screenLength = length( delta );
	float steps = clamp( ceil( screenLength * leave ), 4.0, march.y );
	float offset = fract( ( PatternIndex( texel ) + 0.5 ) / 16.0 + frameInfo.x );
	float before = 0.0;
	float depthBefore = 1.0 / from.z;
	for ( int i = 0; i < 64; ++i ) {
		if ( float( i ) >= steps ) {
			break;
		}
		float u = ( float( i ) + offset ) / steps;
		float along = u * ( 0.25 + 0.75 * u ) * leave;
		vec3 point = mix( from, to, along );
		float rayDepth = 1.0 / point.z;
		int level = int( clamp( floor( log2( max( ( along - before ) * screenLength, 1.0 ) ) - 1.0 ), 0.0, march.z ) );
		float depth = texelFetch( LinearDepth, ivec2( point.xy ) >> level, level ).x;
		if ( depth > 0.0 && max( rayDepth, depthBefore ) > depth && min( rayDepth, depthBefore ) < depth + Thickness( depth ) ) {
			float low = before;
			float high = along;
			for ( int j = 0; j < 6; ++j ) {
				float middle = 0.5 * ( low + high );
				vec3 between = mix( from, to, middle );
				float found = ViewDepthAt( ivec2( between.xy ) );
				if ( found > 0.0 && 1.0 / between.z > found ) {
					high = middle;
				} else {
					low = middle;
				}
			}
			vec3 end = mix( from, to, high );
			float endDepth = 1.0 / end.z;
			float found = ViewDepthAt( ivec2( end.xy ) );
			vec3 struckPosition = ViewPosition( floor( end.xy ) + 0.5, found );
			// Depth changes so fast along a surface seen at a grazing angle that
			// a ray leaving it can pass behind its own next pixel.
			bool own = dot( struckPosition - surface.position, surface.plane ) < clearance * 0.5;
			if ( found > 0.0 && !own && endDepth >= found && endDepth - found < Thickness( found ) ) {
				// The weapon covers what is behind it, and a surface seen from
				// behind has not been lit for the ray's side.
				vec4 struck = SurfaceAt( ivec2( end.xy ) );
				float kind = SurfaceKind( struck );
				if ( kind < 2.5 && ( kind < 0.5 || dot( DecodeOctahedral( struck.xy ), direction ) < 0.25 ) ) {
					float reached = length( ViewPosition( end.xy, endDepth ) - start );
					vec2 position = end.xy / viewInfo.xy;
					vec2 inside = smoothstep( vec2( 0.0 ), vec2( 0.08 ), position ) * smoothstep( vec2( 0.0 ), vec2( 0.08 ), vec2( 1.0 ) - position );
					float trust = inside.x * inside.y * ( 1.0 - smoothstep( march.x * 0.7, march.x, reached ) )
						* ( 1.0 - smoothstep( 0.3, 0.8, dot( direction, normalize( -surface.position ) ) ) );
					return vec4( end.xy, reached, trust );
				}
			}
		}
		before = along;
		depthBefore = rayDepth;
	}
	return none;
}

// Writes the reflected color and ( 1 + distance to what is reflected,
// roughness, plane normal ); the info stays 0 where nothing reflects.
void main() {
	ivec2 texel = min( ivec2( gl_FragCoord.xy ), ivec2( viewInfo.zw ) - 1 );
	Reflector surface;
	if ( !ReadReflector( ReflectionPixel( texel ), surface ) ) {
		SURFACE_SSR_SKIP;
	}
	vec3 direction = reflect( normalize( surface.position ), surface.normal );
	float above = dot( direction, surface.plane );
	if ( above < 0.05 ) {
		// A bump normal can send the mirror ray into the surface itself.
		direction = normalize( direction + surface.plane * ( 0.05 - above ) );
	}
	vec4 hit = March( texel, surface, direction );
	vec4 color = vec4( 0.0 );
	float reached = march.x;
	if ( hit.w > 0.0 ) {
		color = vec4( clamp( textureLod( SceneColor, hit.xy * sceneInfo.xy, 0.0 ).rgb, 0.0, 8.0 ), 1.0 ) * hit.w;
		reached = hit.z;
	}
	if ( material.z > -0.5 && hit.w < 1.0 ) {
		vec3 world = vec3( dot( viewToWorld0.xyz, direction ), dot( viewToWorld1.xyz, direction ), dot( viewToWorld2.xyz, direction ) );
		color += vec4( textureLod( RoomCube, world, surface.roughness * material.z ).rgb, 1.0 ) * ( 1.0 - hit.w );
	}
	SURFACE_SSR_OUT = color;
	SURFACE_SSR_OUT_INFO = vec4( 1.0 + reached, surface.roughness, EncodeOctahedral( surface.plane ) );
}

#elif SURFACE_SSR_MODE == SURFACE_SSR_TEMPORAL

vec3 ToLastView( vec3 position ) {
	vec4 p = vec4( position, 1.0 );
	return vec3( dot( reproject0, p ), dot( reproject1, p ), dot( reproject2, p ) );
}

// Joins this frame's reflection with the last ones where the texel stood on the
// same plane. A sharp reflection moves with what it shows, a rough one with its
// surface. History outside the range of the frame around it is pulled into it,
// which drops what moved in the reflection.
// Writes the color and ( view depth, plane normal, frames ).
void main() {
	ivec2 texel = min( ivec2( gl_FragCoord.xy ), ivec2( viewInfo.zw ) - 1 );
	ivec2 pixel = ReflectionPixel( texel );
	vec4 current = texelFetch( Reflection, texel, 0 );
	vec4 info = texelFetch( ReflectionInfo, texel, 0 );
	if ( info.x < 0.5 ) {
		SURFACE_SSR_OUT = vec4( 0.0 );
		SURFACE_SSR_OUT_INFO = vec4( -1.0, 0.0, 0.0, 0.0 );
		return;
	}
	float viewDepth = ViewDepthAt( pixel );
	float kind = SurfaceKind( SurfaceAt( pixel ) );
	float frames = 1.0;
	vec4 result = current;
	if ( frameInfo.y > 0.5 && kind > 0.5 && kind < 1.5 ) {
		vec3 position = ViewPosition( vec2( pixel ) + 0.5, viewDepth );
		vec3 plane = DecodeOctahedral( info.zw );
		float follow = ( info.x - 1.0 ) * ( 1.0 - smoothstep( 0.15, 0.4, info.y ) );
		vec3 seen = ToLastView( position * ( 1.0 + follow / max( length( position ), 1.0 ) ) );
		vec3 lastPosition = ToLastView( position );
		vec3 lastPlane = vec3( dot( reproject0.xyz, plane ), dot( reproject1.xyz, plane ), dot( reproject2.xyz, plane ) );
		if ( seen.z < -kNearPlane ) {
			vec2 ndc = seen.xy / ( -seen.z * previousProjection.xy ) - previousProjection.zw;
			vec2 st = ( ( ndc * 0.5 + 0.5 ) * viewInfo.xy - 0.5 ) / sourceInfo.w;
			vec2 base = floor( st );
			vec2 fraction = st - base;
			float tolerance = max( viewDepth * 0.01, 0.5 );
			vec4 history = vec4( 0.0 );
			float age = 0.0;
			float total = 0.0;
			for ( int i = 0; i < 4; ++i ) {
				ivec2 corner = ivec2( i & 1, i >> 1 );
				ivec2 source = ivec2( base ) + corner;
				if ( source.x < 0 || source.y < 0 || source.x >= int( viewInfo.z ) || source.y >= int( viewInfo.w ) ) {
					continue;
				}
				vec4 old = texelFetch( HistoryInfo, source, 0 );
				vec2 oldNdc = ( vec2( ReflectionPixel( source ) ) + 0.5 ) / viewInfo.xy * 2.0 - 1.0;
				vec3 oldPosition = vec3( old.x * ( oldNdc + previousProjection.zw ) * previousProjection.xy, -old.x );
				float weight = ( corner.x == 1 ? fraction.x : 1.0 - fraction.x ) * ( corner.y == 1 ? fraction.y : 1.0 - fraction.y );
				if ( old.x > 0.0 && abs( dot( oldPosition - lastPosition, lastPlane ) ) < tolerance
						&& dot( DecodeOctahedral( old.yz ), lastPlane ) > 0.9 ) {
					history += texelFetch( History, source, 0 ) * weight;
					age += old.w * weight;
					total += weight;
				}
			}
			if ( total > 0.05 ) {
				history /= total;
				age /= total;
				vec4 mean = vec4( 0.0 );
				vec4 square = vec4( 0.0 );
				ivec2 last = ivec2( viewInfo.zw ) - 1;
				for ( int y = -1; y <= 1; ++y ) {
					for ( int x = -1; x <= 1; ++x ) {
						ivec2 tap = clamp( texel + ivec2( x, y ), ivec2( 0 ), last );
						vec4 value = texelFetch( ReflectionInfo, tap, 0 ).x > 0.5 ? texelFetch( Reflection, tap, 0 ) : current;
						mean += value;
						square += value * value;
					}
				}
				mean /= 9.0;
				vec4 spread = 1.25 * sqrt( max( square / 9.0 - mean * mean, vec4( 0.0 ) ) ) + vec4( 0.01 );
				history = clamp( history, mean - spread, mean + spread );
				frames = min( age + 1.0, frameInfo.z );
				result = mix( history, current, 1.0 / max( frames, 1.0 ) );
			}
		}
	}
	SURFACE_SSR_OUT = result;
	SURFACE_SSR_OUT_INFO = vec4( viewDepth, info.zw, frames );
}

#elif SURFACE_SSR_MODE == SURFACE_SSR_FILTER

// One axis (passInfo.xy) of a Gaussian as wide on screen as the surface's lobe
// is at the distance of what it reflects. Taps count on the same plane and with
// a like roughness.
void main() {
	ivec2 texel = min( ivec2( gl_FragCoord.xy ), ivec2( viewInfo.zw ) - 1 );
	ivec2 pixel = ReflectionPixel( texel );
	vec4 centre = texelFetch( Reflection, texel, 0 );
	vec4 info = texelFetch( ReflectionInfo, texel, 0 );
	SURFACE_SSR_OUT = centre;
	if ( info.x < 0.5 ) {
		return;
	}
	float viewDepth = ViewDepthAt( pixel );
	float reached = info.x - 1.0;
	float spread = 1.4 * info.y * info.y * reached * march.w / max( viewDepth + reached, 1.0 ) / sourceInfo.w;
	if ( spread < 0.5 ) {
		return;
	}
	spread = min( spread, 12.0 ) / 6.0;
	vec2 slope = DepthSlope( pixel, viewDepth );
	vec3 plane = DecodeOctahedral( info.zw );
	float invTolerance = 1.0 / max( viewDepth * 0.03, 1.0 );
	ivec2 axis = ivec2( passInfo.xy );
	ivec2 last = ivec2( viewInfo.zw ) - 1;
	vec4 total = centre;
	float weightSum = 1.0;
	for ( int i = 0; i < 12; ++i ) {
		int step = i < 6 ? i - 6 : i - 5;
		ivec2 tapTexel = texel + axis * int( floor( float( step ) * spread + 0.5 ) );
		if ( tapTexel.x < 0 || tapTexel.y < 0 || tapTexel.x > last.x || tapTexel.y > last.y || tapTexel == texel ) {
			continue;
		}
		vec4 tapInfo = texelFetch( ReflectionInfo, tapTexel, 0 );
		if ( tapInfo.x < 0.5 ) {
			continue;
		}
		ivec2 tapPixel = ReflectionPixel( tapTexel );
		float difference = abs( viewDepth + dot( slope, vec2( tapPixel - pixel ) ) - ViewDepthAt( tapPixel ) );
		float share = float( step ) / 6.0;
		float weight = exp( -2.0 * share * share ) * max( 0.0, 1.0 - difference * invTolerance )
			* max( 0.0, 1.0 - 4.0 * abs( tapInfo.y - info.y ) )
			* clamp( dot( DecodeOctahedral( tapInfo.zw ), plane ) * 10.0 - 9.0, 0.0, 1.0 );
		total += texelFetch( Reflection, tapTexel, 0 ) * weight;
		weightSum += weight;
	}
	SURFACE_SSR_OUT = total / weightSum;
}

#else

// The reflection of a view pixel: its own texel at full size, else the texels
// around it, bilinearly over those on its own plane.
vec4 ResolvedReflection( ivec2 pixel, Reflector surface ) {
	int scale = int( sourceInfo.w );
	ivec2 last = ivec2( viewInfo.zw ) - 1;
	ivec2 base = pixel / scale;
	vec2 fraction = vec2( pixel - base * scale ) / float( scale );
	float invTolerance = 1.0 / max( surface.viewDepth * 0.03, 1.0 );
	vec4 total = vec4( 0.0 );
	float weightSum = 0.0;
	for ( int i = 0; i < 4; ++i ) {
		ivec2 corner = ivec2( i & 1, i >> 1 );
		float weight = ( corner.x == 1 ? fraction.x : 1.0 - fraction.x ) * ( corner.y == 1 ? fraction.y : 1.0 - fraction.y );
		if ( weight <= 0.0 ) {
			continue;
		}
		ivec2 texel = min( base + corner, last );
		vec4 info = texelFetch( ReflectionInfo, texel, 0 );
		if ( info.x < 0.5 ) {
			continue;
		}
		ivec2 tapPixel = ReflectionPixel( texel );
		float difference = abs( surface.viewDepth + dot( surface.slope, vec2( tapPixel - pixel ) ) - ViewDepthAt( tapPixel ) );
		weight *= max( 0.0, 1.0 - difference * invTolerance )
			* clamp( dot( DecodeOctahedral( info.zw ), surface.plane ) * 4.0 - 2.0, 0.0, 1.0 );
		total += texelFetch( Reflection, texel, 0 ) * weight;
		weightSum += weight;
	}
	return weightSum > 0.0001 ? total / weightSum : vec4( 0.0 );
}

float FresnelReflectance( float metalness, float roughness, float cosine ) {
	float facing = 0.04 + 0.92 * metalness;
	float grazing = max( 1.0 - roughness, facing );
	float away = 1.0 - clamp( cosine, 0.0, 1.0 );
	return facing + ( grazing - facing ) * away * away * away * away * away;
}

float GlossWeight( float roughness ) {
	return 1.0 - smoothstep( material.y * 0.6, material.y, roughness );
}

// Lays the reflection over the scene in linear light, as a color to add and the
// share of the scene it replaces.
void main() {
	ivec2 pixel = ivec2( gl_FragCoord.xy - passInfo.xy );
	if ( passInfo.z > 0.5 ) {
		pixel.y = int( viewInfo.y ) - 1 - pixel.y;
	}
	bool alone = passInfo.w > 0.5;
	Reflector surface;
	bool reflects = ReadReflector( pixel, surface );
	if ( !reflects && !alone ) {
		SURFACE_SSR_SKIP;
	}
	vec4 reflection = reflects ? ResolvedReflection( pixel, surface ) : vec4( 0.0 );
	if ( alone ) {
		SURFACE_SSR_OUT = vec4( reflection.rgb, 1.0 );
		return;
	}
	float cosine = dot( surface.normal, normalize( -surface.position ) );
	float strength = FresnelReflectance( surface.metalness, surface.roughness, cosine );
	float away = 1.0 - clamp( cosine, 0.0, 1.0 );
	strength = mix( strength, max( strength, 0.06 + 0.94 * away * away * away * away ), surface.wet );
	strength *= GlossWeight( surface.roughness ) * ( 1.0 - 0.92 * surface.matte ) * material.x;
	float share = min( strength * reflection.a, 1.0 );
	if ( share <= 0.0005 ) {
		SURFACE_SSR_SKIP;
	}
	vec3 scene = max( texelFetch( SceneColor, pixel, 0 ).rgb, vec3( 0.0 ) );
	vec3 reflected = reflection.rgb / reflection.a;
	vec3 lit = pow( mix( pow( scene, vec3( 2.2 ) ), pow( reflected, vec3( 2.2 ) ), share ), vec3( 1.0 / 2.2 ) );
	SURFACE_SSR_OUT = vec4( max( lit - scene * ( 1.0 - share ), vec3( 0.0 ) ), share );
}

#endif
// [/surface-ssr-body]

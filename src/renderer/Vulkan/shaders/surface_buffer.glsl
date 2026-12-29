// The surface buffer's material fetch (REN-23), shared text with
// content/baseoq4/pak0/glprogs/surface_buffer.fs: both files hold the same
// lines from here to the end mark. SurfaceBufferCore.h describes the output.
// [surface-buffer-body]
vec2 EncodeOctahedral( vec3 n ) {
	vec3 a = abs( n );
	vec2 e = n.xy / max( a.x + a.y + a.z, 1.0e-12 );
	if ( n.z < 0.0 ) {
		e = ( vec2( 1.0 ) - abs( e.yx ) ) * vec2( e.x >= 0.0 ? 1.0 : -1.0, e.y >= 0.0 ? 1.0 : -1.0 );
	}
	return e;
}

vec3 SafeNormal( vec3 v, vec3 fallback ) {
	float lengthSq = dot( v, v );
	return lengthSq > 1.0e-12 ? v * inversesqrt( lengthSq ) : fallback;
}

// encoding: 0 flat, 1 alpha-green-blue, 2 red-green, 3 red-green-blue.
vec3 DecodeNormalMap( vec4 texel, float encoding, float scale ) {
	if ( encoding < 0.5 ) {
		return vec3( 0.0, 0.0, 1.0 );
	}
	vec3 n;
	if ( encoding > 1.5 && encoding < 2.5 ) {
		n.xy = ( texel.rg * 2.0 - 1.0 ) * scale;
		n.z = sqrt( max( 1.0 - dot( n.xy, n.xy ), 0.0 ) );
	} else {
		n = ( encoding > 2.5 ? texel.rgb : texel.agb ) * 2.0 - 1.0;
		n.xy *= scale;
	}
	return SafeNormal( n, vec3( 0.0, 0.0, 1.0 ) );
}

bool HasFlag( float flags, float bit ) {
	return mod( floor( flags / bit ), 2.0 ) > 0.5;
}

// The depth fill's alpha test; 1 where the draw has none.
float CoverageAlpha() {
	return alphaInfo.x != 0.0 ? texture( AlphaMap, vAlphaTexCoord ).a * alphaInfo.z : 1.0;
}

bool Covered( float alpha ) {
	if ( alphaInfo.x == 0.0 ) {
		return true;
	}
	if ( alphaInfo.x > 2.5 ) {
		return alpha >= max( alphaInfo.y, 0.001 );
	}
	return alphaInfo.x < 0.0 ? alpha < alphaInfo.y : alphaInfo.x > 1.5 ? alpha == alphaInfo.y : alpha > alphaInfo.y;
}

vec4 SurfaceTexel() {
	// The polygon's own normal, facing the viewer. Every visible side of a
	// two-sided surface then gets a normal on the viewer's side, whatever the
	// winding or a mirrored model did.
	vec3 view = SafeNormal( -vViewPosition, vec3( 0.0, 0.0, 1.0 ) );
	vec3 face = SafeNormal( cross( dFdx( vViewPosition ), dFdy( vViewPosition ) ), view );
	if ( dot( face, view ) < 0.0 ) {
		face = -face;
	}
	vec3 smoothNormal = SafeNormal( vViewNormal, face );
	if ( dot( smoothNormal, face ) < 0.0 ) {
		smoothNormal = -smoothNormal;
	}

	vec3 mapped = DecodeNormalMap( texture( BumpMap, vBumpTexCoord ), normalInfo.x, normalInfo.y );
	float roughness = response.x;
	float metalness = response.y;
	vec4 data = texture( SpecularMap, vSpecularTexCoord );
	if ( HasFlag( layerInfo.y, 1.0 ) ) {
		roughness *= data.g;
		metalness *= data.b;
	} else {
		if ( HasFlag( layerInfo.y, 2.0 ) ) {
			metalness *= texture( MetallicMap, vSpecularTexCoord ).r;
		}
		if ( HasFlag( layerInfo.y, 4.0 ) ) {
			roughness *= data.r;
		}
	}
	if ( layerInfo.x > 0.5 ) {
		float first = layerInfo.x > 1.5 ? 1.0 - vVertexColor.r : vVertexColor.r;
		vec3 mappedBlend = DecodeNormalMap( texture( BlendBumpMap, vBlendBumpTexCoord ), normalInfo.z, normalInfo.w );
		mapped = SafeNormal( mix( mappedBlend, mapped, first ), vec3( 0.0, 0.0, 1.0 ) );
		float blendRoughness = response.z;
		float blendMetalness = response.w;
		if ( HasFlag( layerInfo.y, 8.0 ) ) {
			vec4 blendData = texture( BlendSpecularMap, vSpecularTexCoord );
			blendRoughness *= blendData.g;
			blendMetalness *= blendData.b;
		}
		roughness = mix( blendRoughness, roughness, first );
		metalness = mix( blendMetalness, metalness, first );
	}
	if ( specularColor.w > 0.0 ) {
		float luminance = dot( data.rgb * specularColor.rgb, vec3( 0.2126, 0.7152, 0.0722 ) );
		roughness = clamp( roughness - luminance * specularColor.w, 0.12, 0.95 );
	}

	vec3 tangent = SafeNormal( vViewTangent - smoothNormal * dot( vViewTangent, smoothNormal ), vec3( 0.0 ) );
	vec3 bitangent = SafeNormal( vViewBitangent - smoothNormal * dot( vViewBitangent, smoothNormal ), vec3( 0.0 ) );
	vec3 normal = SafeNormal( tangent * mapped.x + bitangent * mapped.y + smoothNormal * mapped.z, smoothNormal );
	float side = dot( normal, face );
	if ( side < 0.05 ) {
		// A normal that leans behind its own polygon stays just in front of it.
		normal = SafeNormal( normal + face * ( 0.05 - side ), face );
	}
	return vec4( EncodeOctahedral( normal ), clamp( roughness, 0.045, 1.0 ),
		layerInfo.z + 0.5 * clamp( metalness, 0.0, 1.0 ) );
}
// [/surface-buffer-body]

// Copyright (C) 2026 DarkMatter Productions
#ifndef OPENQ4_AUTO_PBR_DEFAULTS_H
#define OPENQ4_AUTO_PBR_DEFAULTS_H

// The built-in rule table, in the text format of AutoPBRCore.h. It names the
// stock game's own folders, naming habits and material types; the values are
// estimates of what the painted textures show. Rules are tried from the top.
//
// Most Quake 4 metal is painted, scuffed or grimy, and its diffuse maps already
// carry that. Metalness therefore stays partial for everything but bare parts:
// the painted share keeps its diffuse light, and the rest reflects.
static const char OPENQ4_AUTO_PBR_DEFAULT_TABLE[] = R"TABLE(
version 1

// Not surfaces of the world, or lit only by what is painted on them.
rule { name "gfx/*" "guis/*" "fonts/*" "lights/*" "textures/skies*" "*skybox*" "textures/editor*" "*flare*" "*caustic*" off }

// Surface state that changes one value of whatever material carries it.
rule { name "*_wet*" "*wet_*" roughness 0.22 }
rule { name "*dusty*" "*_dust*" "*grime*" "*grimy*" "*_dirty*" roughness 0.74 reflect 0.35 }

// People and creatures.
rule { name "models/*eye*" "models/*teeth*" roughness 0.28 metalness 0.0 reflect 0.5 }
rule { name "*flesh*" "*meat*" "*gore*" "*guts*" "*organ*" "*intestin*" "*blood*" "models/gibs/*" "*bodies_parts*" roughness 0.38 metalness 0.0 reflect 0.45 }
rule { name "models/characters/*head*" "models/tube_marine/*" "models/characters/tube_marine/*" roughness 0.52 metalness 0.0 reflect 0.4 }
rule { name "models/characters/*" roughness 0.62 metalness 0.1 reflect 0.4 }
rule { name "models/monsters/*" type "armor" "monstermetal" roughness 0.42 metalness 0.65 reflect 0.6 }
rule { name "models/monsters/*" type flesh roughness 0.46 metalness 0.15 reflect 0.45 }
rule { name "models/monsters/*" roughness 0.46 metalness 0.4 reflect 0.5 }

// Weapons, items and vehicles.
rule { name "models/weapons/*" "models/ammo/*" roughness 0.4 metalness 0.65 reflect 0.6 }
rule { name "*banner*" "*_flag*" "*cloth*" "*fabric*" "*canvas*" roughness 0.9 metalness 0.0 reflect 0.2 }
rule { name "models/items/*" "models/pick_ups/*" roughness 0.42 metalness 0.5 reflect 0.55 }
rule { name "models/vehicles/*glass*" "models/vehicles/*window*" roughness 0.12 metalness 0.0 reflect 0.8 }
rule { name "models/vehicles/*" "models/splashdamage/*" roughness 0.46 metalness 0.5 reflect 0.55 }

// Glass that is drawn opaque, and liquids.
rule { name "*glass*" roughness 0.12 metalness 0.0 reflect 0.8 }
rule { type "glass" "bpglass" roughness 0.12 metalness 0.0 reflect 0.8 }
rule { surface glass roughness 0.12 metalness 0.0 reflect 0.8 }
rule { name "*water*" "*slime*" "*fluid*" "*liquid*" "*sludge*" "*mush*" roughness 0.2 metalness 0.0 reflect 0.6 }
rule { type "water" "oil" "gelatinousfluid" roughness 0.15 metalness 0.0 reflect 0.6 }
rule { surface liquid roughness 0.15 metalness 0.0 reflect 0.6 }

// Ground, stone and masonry.
rule { name "textures/rock/*" "*rock0*" "*rock1*" "*_rock*" "*smoothrock*" "*sharprock*" "*sand0*" "*skysand*" "*strata*" "*gravel*" "*_mud*" "*_dirt*" roughness 0.92 metalness 0.0 reflect 0.15 }
rule { type "rock" "dirt" "sand" "gravel" roughness 0.92 metalness 0.0 reflect 0.15 }
rule { name "*concrete*" "*brick*" "*plaster*" "*cement*" "*roadway*" "*smolder*" roughness 0.84 metalness 0.0 reflect 0.2 }
rule { type concrete roughness 0.84 metalness 0.0 reflect 0.2 }
rule { surface stone roughness 0.86 metalness 0.0 reflect 0.2 }
rule { name "*_ice*" "*_ice" roughness 0.18 metalness 0.0 reflect 0.6 }

// Soft and moulded parts.
rule { name "*wood*" "*cardboard*" "*_paper*" "*foam*" "*floormat*" roughness 0.8 metalness 0.0 reflect 0.2 }
rule { surface wood roughness 0.78 metalness 0.0 reflect 0.2 }
rule { surface cardboard roughness 0.9 metalness 0.0 reflect 0.15 }
rule { name "*rubber*" "*hose*" "*tire*" "*conveyor*belt*" "*wire*" "*cable*" roughness 0.68 metalness 0.0 reflect 0.3 }
rule { type rubber roughness 0.72 metalness 0.0 reflect 0.25 }
rule { name "*plastic*" roughness 0.4 metalness 0.0 reflect 0.45 }
rule { type plastic roughness 0.4 metalness 0.0 reflect 0.45 }
rule { surface plastic roughness 0.4 metalness 0.0 reflect 0.45 }

// Bare and corroded metal.
rule { name "*chrome*" "*blkchrm*" "*mirror*" roughness 0.16 metalness 1.0 reflect 0.9 }
rule { name "*rust*" "*corrod*" roughness 0.72 metalness 0.45 reflect 0.45 }

// A lit surface whose author gave it no specular map is not meant to shine.
rule { stage nospecular roughness 0.82 metalness 0.1 reflect 0.3 }

rule { name "*metal*" "*steel*" "*rivet*" "*grate*" "*grill*" "*girder*" "*gear*" "*chain*" "*railing*" "*fence*" "*ladder*" "*_vent*" "*vent_*" "*blade*" "*hook*" "*piston*" roughness 0.44 metalness 0.75 reflect 0.65 }
rule { name "*pipe*" "*tube*" "*duct*" "*tank*" "*barrel*" "*strut*" "*beam*" "*support*" "*brace*" "*bolt*" "*platform*" "*elevator*" "*lift*" "*crane*" roughness 0.46 metalness 0.65 reflect 0.6 }

// Machinery.
rule { name "*console*" "*monitor*" "*screen*" "*keypad*" "*computer*" "*cpu*" "*electronic*" "*button*" "*switch*" "*terminal/media*" roughness 0.42 metalness 0.35 reflect 0.5 }
rule { type electronics roughness 0.42 metalness 0.35 reflect 0.5 }
rule { name "*light*" "*lamp*" roughness 0.44 metalness 0.35 reflect 0.5 }
rule { type "solidmetal" "hollowmetal" roughness 0.46 metalness 0.65 reflect 0.6 }
rule { surface "metal" "ricochet" roughness 0.46 metalness 0.65 reflect 0.6 }

// The tiled and enamelled medical sets.
rule { name "textures/medlabs/*wall*" "textures/medlabs/*ceiling*" "textures/medlabs/*floor*" roughness 0.42 metalness 0.3 reflect 0.5 }

// Building sets.
rule { name "*trim*" "*rim*" "*edge*" roughness 0.48 metalness 0.6 reflect 0.55 }
rule { name "*floor*" "*flr*" "*step*" "*stair*" "*walkway*" "*bridge*" roughness 0.54 metalness 0.5 reflect 0.5 }
rule { name "*door*" "*gate*" "*crate*" "*container*" "*box*" "*locker*" "*hatch*" roughness 0.48 metalness 0.5 reflect 0.52 }
rule { name "*wall*" "*panel*" "*ceil*" "*pillar*" "*column*" "*tun*" "*shaft*" "*buttress*" "*plate*" "*window*" roughness 0.54 metalness 0.45 reflect 0.5 }

rule { name "models/mapobjects/*" roughness 0.5 metalness 0.5 reflect 0.52 }
rule { name "textures/*" roughness 0.58 metalness 0.35 reflect 0.45 }
rule { name "*" roughness 0.62 metalness 0.0 reflect 0.4 }
)TABLE";

#endif

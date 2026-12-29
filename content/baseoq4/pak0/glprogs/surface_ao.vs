#version 130

// A fullscreen quad; surface_ao.fs addresses its texels by gl_FragCoord.
void main() {
	gl_Position = ftransform();
}

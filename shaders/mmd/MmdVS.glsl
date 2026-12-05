#version 430
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=3) in vec4 vertexColor;
layout(location=4) in vec2 uv;
layout(location=7) in vec3 previousPosition;
uniform mat4 previousVP;
uniform vec2 frameDelta;
uniform bool hasHistory;
out vec2 pixelMotion;
uniform mat4 vp;
uniform vec2 viewport;
uniform float edgeWidth;
out vec3 world;
out vec3 surfaceNormal;
out vec2 texcoord;
void main(){
    world=position;surfaceNormal=normal;texcoord=uv;
    vec4 clip=vp*vec4(position,1.0);
    pixelMotion=vec2(0);
    if(hasHistory){
        vec4 old=previousVP*vec4(previousPosition,1);
        if(old.w>0 && clip.w>0)pixelMotion=(clip.xy/clip.w-old.xy/old.w)*.5*viewport+frameDelta;
    }
    if(edgeWidth>0.0){
        vec4 displaced=vp*vec4(position+normal*0.001,1.0);
        vec2 direction=(displaced.xy/displaced.w-clip.xy/clip.w)*viewport;
        if(length(direction)>0.00001)clip.xy+=normalize(direction)*edgeWidth*vertexColor.a*2.0*clip.w/viewport;
        clip.z+=0.00001*clip.w;
    }
    gl_Position=vec4(clip.xy,2.0*clip.z-clip.w,clip.w);
}

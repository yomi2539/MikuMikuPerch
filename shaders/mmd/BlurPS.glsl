// Reconstruction filter from the original desktop's PostPS.hlsl, in GL pixel coordinates.
#version 430
layout(binding=0) uniform sampler2D sourceColor;
layout(binding=1) uniform sampler2D sourceVelocity;
uniform float longest;
out vec4 pixel;
ivec2 inside(ivec2 p){return clamp(p,ivec2(0),textureSize(sourceColor,0)-1);}
vec2 smear(ivec2 p){
    vec2 v=texelFetch(sourceVelocity,inside(p),0).xy*.5;
    return v*min(1.0,longest/max(.001,length(v)));
}
void main(){
    ivec2 p=ivec2(gl_FragCoord.xy);
    vec4 center=texelFetch(sourceColor,p,0);
    vec2 own=smear(p),strongest=own;
    float best=dot(own,own);
    const vec2 around[8]=vec2[8](vec2(1,0),vec2(.7071,.7071),vec2(0,1),vec2(-.7071,.7071),
                                 vec2(-1,0),vec2(-.7071,-.7071),vec2(0,-1),vec2(.7071,-.7071));
    for(int ring=1;ring<=3;++ring)for(int k=0;k<8;++k){
        vec2 v=smear(p+ivec2(round(around[k]*longest*ring/6.0)));
        float d=dot(v,v);if(d>best){best=d;strongest=v;}
    }
    if(best<.25){pixel=center;return;}
    float noise=fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(.06711056,.00583715))));
    float ownReach=.5*length(own)+.5;
    vec4 sum=vec4(0);int taken=0;
    for(int k=0;k<12;++k){
        vec2 shift=((k+noise)/12.0-.5)*strongest;
        ivec2 q=inside(p+ivec2(round(shift)));
        if(length(shift)<=max(ownReach,.5*length(smear(q))+.5)){sum+=texelFetch(sourceColor,q,0);++taken;}
    }
    pixel=(sum+center*(12-taken))/12.0;
}

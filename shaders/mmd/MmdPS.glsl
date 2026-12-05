#version 430
layout(binding=0) uniform sampler2D baseMap;
layout(binding=1) uniform sampler2D sphereMap;
layout(binding=2) uniform sampler2D toonMap;
uniform vec4 diffuse, ambient, specular, edge, textureMul, textureAdd;
layout(binding=3) uniform sampler2DShadow shadowMap;
uniform mat4 shadowVP;
uniform bool receiveShadow;
uniform vec4 sphereMul,sphereAdd,toonMul,toonAdd;
uniform vec3 eye;
uniform vec3 sunDirection;
uniform ivec3 textures;
uniform float edgeWidth;
in vec3 world;
in vec3 surfaceNormal;
in vec2 texcoord;
in vec2 pixelMotion;
layout(location=0) out vec4 pixel;
layout(location=1) out vec2 motion;
void main(){
    motion=pixelMotion;
    if(edgeWidth>0.0){pixel=edge;return;}
    vec3 n=normalize(surfaceNormal),light=normalize(sunDirection),view=normalize(eye-world);
    float nl=dot(n,light);
    vec4 color=vec4(clamp(ambient.rgb+diffuse.rgb,0.0,1.0),diffuse.a);
    if(textures.x!=0)color*=texture(baseMap,texcoord)*textureMul+textureAdd;
    if(textures.y!=0){
        vec3 right=normalize(cross(vec3(0,1,0),-view));vec3 up=normalize(cross(-view,right));
        vec4 sphere=texture(sphereMap,vec2(dot(n,right),-dot(n,up))*.5+.5)*sphereMul+sphereAdd;
        if(textures.y==1)color.rgb*=sphere.rgb;else color.rgb+=sphere.rgb; color.a*=sphere.a;
    }
    float lit=1;
    if(receiveShadow){
        vec3 uvz=(shadowVP*vec4(world,1.0)).xyz*.5+.5;
        vec2 texel=1.0/vec2(textureSize(shadowMap,0));lit=0;
        for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x)
            lit+=texture(shadowMap,vec3(uvz.xy+vec2(x,y)*texel,uvz.z-.0006))/9.0;
        if(textures.z!=0){
            vec3 dark=(texture(toonMap,vec2(.5,1))*toonMul+toonAdd).rgb;
            lit=min(clamp(nl*3.0,0.0,1.0),lit);color.rgb*=mix(dark,vec3(1),lit);
        }
    } else if(textures.z!=0)color.rgb*=(texture(toonMap,vec2(.5,.5-.5*nl))*toonMul+toonAdd).rgb;
    if(specular.a>0.0)color.rgb+=specular.rgb*pow(max(dot(n,normalize(light+view)),0.0),specular.a)*lit;
    if(color.a<.001)discard;
    pixel=color;
}

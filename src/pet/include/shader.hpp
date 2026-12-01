#pragma once

const char* VERT_SRC = R"(#version 330 core
layout (location = 0) in vec2 aPos;
layout (location = 1) in vec2 aUv;
out vec2 vUv;
void main()
{
    vUv = aUv;
    gl_Position = vec4(aPos, 0.0, 1.0);
})";

const char* FRAG_SRC = R"(#version 330 core
in vec2 vUv;
uniform sampler2D uTex;
uniform sampler2D uNext;
uniform float uMix;
out vec4 FragColor;
void main()
{
    FragColor = mix(texture(uTex, vUv), texture(uNext, vUv), uMix);
})";

static_assert(sizeof(float) == 4, "float size is not 4 bytes");
static_assert(sizeof(VERT_SRC) > 0, "VERT_SRC is empty");
static_assert(sizeof(FRAG_SRC) > 0, "FRAG_SRC is empty");
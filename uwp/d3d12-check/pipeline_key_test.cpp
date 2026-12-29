#include "Emu/RSX/D3D12/D3D12PipelineProperties.h"
#include "Emu/RSX/D3D12/D3D12DepthBias.h"
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <unordered_set>

int main()
{
    D3D12PipelineProperties a{}, b{};
    a.numMRT=1; a.Blend.RenderTarget[0].BlendEnable=TRUE;
    a.Blend.RenderTarget[0].SrcBlend=D3D12_BLEND_SRC_ALPHA;
    a.Blend.RenderTarget[0].DestBlend=D3D12_BLEND_INV_SRC_ALPHA;
    b=a;
    // Poison only SDK padding, retaining every actual state field.
    for(auto& target:b.Blend.RenderTarget)
    {
        const auto offset=offsetof(D3D12_RENDER_TARGET_BLEND_DESC,RenderTargetWriteMask)+sizeof(target.RenderTargetWriteMask);
        std::memset(reinterpret_cast<char*>(&target)+offset,0xcd,sizeof(target)-offset);
    }
    constexpr auto first=offsetof(D3D12_DEPTH_STENCIL_DESC,StencilWriteMask)+sizeof(b.DepthStencil.StencilWriteMask);
    constexpr auto last=offsetof(D3D12_DEPTH_STENCIL_DESC,FrontFace);
    std::memset(reinterpret_cast<char*>(&b.DepthStencil)+first,0xab,last-first);
    const auto hash=std::hash<D3D12PipelineProperties>{};
    if(!(a==b)||hash(a)!=hash(b))return 1;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC da{}, db{};
    da.BlendState=a.Blend;da.DepthStencilState=a.DepthStencil;
    db.BlendState=b.Blend;db.DepthStencilState=b.DepthStencil;
    d3d12::canonicalize_pipeline_state_padding(da);
    d3d12::canonicalize_pipeline_state_padding(db);
    if(std::memcmp(&da,&db,sizeof(da)))return 8;
    std::unordered_set<D3D12PipelineProperties> cache;
    cache.insert(a);cache.insert(b);
    if(cache.size()!=1)return 2;
    std::swap(b.Blend.RenderTarget[0].SrcBlend,b.Blend.RenderTarget[0].DestBlend);
    if(a==b||hash(a)==hash(b))return 3;
    cache.insert(b);if(cache.size()!=2)return 4;
    std::unordered_set<std::size_t> hashes;
    for(unsigned i=0;i<10000;++i){b.Rasterization.DepthBias=i;hashes.insert(hash(b));}
    if(hashes.size()!=10000)return 5;
    // Preserve the old bitwise distinction for floating state, including -0.
    b=a;b.Rasterization.DepthBiasClamp=-0.f;if(a==b)return 6;
    a.PolygonOffset=d3d12::polygon_offset(a.Rasterization,true,0.f,1.1f);
    b=a;b.PolygonOffset=d3d12::polygon_offset(b.Rasterization,true,0.f,1.2f);
    if(!(a==b)||hash(a)!=hash(b))return 7;
    b.PolygonOffset=d3d12::polygon_offset(b.Rasterization,true,0.f,1.6f);
    if(a==b)return 9;
    a={};a.numMRT=1;b=a;
    b.Blend.RenderTarget[0].SrcBlend=D3D12_BLEND_SRC_ALPHA;
    b.Blend.RenderTarget[0].BlendOp=D3D12_BLEND_OP_SUBTRACT;
    b.Blend.RenderTarget[0].LogicOp=D3D12_LOGIC_OP_XOR;
    b.DepthStencil.DepthFunc=D3D12_COMPARISON_FUNC_NEVER;
    b.DepthStencil.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
    b.DepthStencil.StencilWriteMask=5;
    b.DepthStencil.BackFace.StencilPassOp=D3D12_STENCIL_OP_REPLACE;
    b.Blend.RenderTarget[7].BlendEnable=TRUE;
    if(!(a==b)||hash(a)!=hash(b))return 10;
    b.Blend.RenderTarget[0].RenderTargetWriteMask=1;if(a==b)return 11;
    b=a;b.Blend.RenderTarget[0].BlendEnable=TRUE;if(a==b)return 12;
    a.DepthStencil.DepthEnable=TRUE;b=a;b.DepthStencil.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;if(a==b)return 13;
    a.DepthStencil.StencilEnable=TRUE;b=a;b.DepthStencil.StencilWriteMask=1;if(a==b)return 14;
    a={};a.numMRT=2;a.Blend.IndependentBlendEnable=TRUE;b=a;
    b.Blend.RenderTarget[1].RenderTargetWriteMask=1;if(a==b)return 15;
    a.Blend.IndependentBlendEnable=FALSE;b=a;
    b.Blend.RenderTarget[1].RenderTargetWriteMask=1;if(!(a==b))return 16;
    std::puts("PIPELINE_KEY_PASS padding_ignored=1 semantic_variants_distinct=1 unique_hashes=10000");
}

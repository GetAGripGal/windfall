/*
 * SPDX-License-Identifier: MIT
 * Mesh shaders through Metal itself: a Mac's own device, or Windfall's in an app. Sixteen object threadgroups each start none to
 * three mesh threadgroups, each of which draws a square of a grid of 16 x 4 in a color of its own. Every pixel is checked.
 *   clang -O2 -fobjc-arc app_meshes_mac.m -framework Foundation -framework Metal -o app_meshes_mac && ./app_meshes_mac
 */
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>
#include <string.h>

enum { COLUMNS = 16, ROWS = 4, CELL = 8, W = COLUMNS * CELL, H = ROWS * CELL };
static NSString *const source = @""
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct Payload { uint column; };\n"
    "struct Corner { float4 at [[position]]; };\n"
    "struct Square { uint2 cell [[flat]]; };\n"
    "[[object]] void start(object_data Payload &p [[payload]], uint g [[threadgroup_position_in_grid]], mesh_grid_properties grid) {\n"
    "    p.column = g;\n"
    "    grid.set_threadgroups_per_grid(uint3(g % 4, 1, 1));\n"
    "}\n"
    "[[mesh]] void square(mesh<Corner, Square, 4, 2, topology::triangle> m, const object_data Payload &p [[payload]],\n"
    "                     uint t [[thread_index_in_threadgroup]], uint row [[threadgroup_position_in_grid]]) {\n"
    "    float2 c = float2(p.column + (t & 1), row + (t >> 1)) / float2(16, 4) * 2 - 1;\n"
    "    m.set_vertex(t, Corner{float4(c.x, -c.y, 0, 1)});\n"
    "    if (t < 2) {\n"
    "        for (uint i = 0; i < 3; i++) m.set_index(t * 3 + i, t + i);\n"
    "        m.set_primitive(t, Square{uint2(p.column, row)});\n"
    "    }\n"
    "    if (!t) m.set_primitive_count(2);\n"
    "}\n"
    "struct In { Square s; };\n"
    "fragment float4 paint(In in [[stage_in]]) { return float4(float(in.s.cell.x + 1) / 255, float(in.s.cell.y + 1) / 255, 1, 1); }\n";

int main(void) {
    @autoreleasepool {
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        printf("device: %s, mesh shaders %d\n", dev.name.UTF8String, [dev supportsFamily:MTLGPUFamilyMetal3]);
        NSError *error = nil;
        MTLCompileOptions *o = [MTLCompileOptions new];
        o.languageVersion = MTLLanguageVersion3_0;
        id<MTLLibrary> lib = [dev newLibraryWithSource:source options:o error:&error];
        if (!lib) return printf("no library: %s\n", error.localizedDescription.UTF8String), 1;
        MTLMeshRenderPipelineDescriptor *d = [MTLMeshRenderPipelineDescriptor new];
        d.objectFunction = [lib newFunctionWithName:@"start"];
        d.meshFunction = [lib newFunctionWithName:@"square"];
        d.fragmentFunction = [lib newFunctionWithName:@"paint"];
        d.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
        d.payloadMemoryLength = 16;
        d.maxTotalThreadgroupsPerMeshGrid = 4;
        id<MTLRenderPipelineState> pipe = [dev newRenderPipelineStateWithMeshDescriptor:d options:0 reflection:nil error:&error];
        if (!pipe) return printf("no pipeline: %s\n", error.localizedDescription.UTF8String), 1;
        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:W height:H mipmapped:NO];
        td.usage = MTLTextureUsageRenderTarget;
        td.storageMode = MTLStorageModePrivate;
        id<MTLTexture> tex = [dev newTextureWithDescriptor:td];
        id<MTLBuffer> out = [dev newBufferWithLength:W * H * 4 options:MTLResourceStorageModeShared];
        MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = tex;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
        id<MTLCommandBuffer> c = [[dev newCommandQueue] commandBuffer];
        id<MTLRenderCommandEncoder> e = [c renderCommandEncoderWithDescriptor:pass];
        [e setRenderPipelineState:pipe];
        [e drawMeshThreadgroups:MTLSizeMake(COLUMNS, 1, 1) threadsPerObjectThreadgroup:MTLSizeMake(1, 1, 1) threadsPerMeshThreadgroup:MTLSizeMake(4, 1, 1)];
        [e endEncoding];
        id<MTLBlitCommandEncoder> b = [c blitCommandEncoder];
        [b copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(W, H, 1)
                  toBuffer:out destinationOffset:0 destinationBytesPerRow:W * 4 destinationBytesPerImage:W * H * 4];
        [b endEncoding];
        [c commit];
        [c waitUntilCompleted];
        if (c.status != MTLCommandBufferStatusCompleted) return printf("failed: %s\n", c.error.localizedDescription.UTF8String), 1;
        const uint8_t *p = out.contents;
        int wrong = 0;
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++, p += 4) {
                const int column = x / CELL, row = y / CELL, drawn = row < column % 4;
                const uint8_t want[4] = {drawn ? column + 1 : 0, drawn ? row + 1 : 0, drawn ? 255 : 0, drawn ? 255 : 0};
                if (memcmp(p, want, 4) && wrong++ < 5)
                    printf("pixel %d, %d: %d %d %d %d, not %d %d %d %d\n", x, y, p[0], p[1], p[2], p[3], want[0], want[1], want[2], want[3]);
            }
        }
        printf("mesh shaders: %s, %d of %d pixels wrong\n", wrong ? "WRONG" : "ok", wrong, W * H);
        return wrong != 0;
    }
}

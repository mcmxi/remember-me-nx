# Remember Me: notes on the Direct3D hooks (gate 3, 2026-12-07)

Remember Me links `D3D9LTCG 2.0.21173`. The base, asura-nx, has Renut's hooks at Asura's Wrath's addresses (2.0.20871).
`tools/rm_hook_remap.py` holds the map and its evidence, writes the table below and the addresses in the sources, and
checks them (`--check`). Read from the generated code; **nothing here has been run with the renderer on yet.**

## Result

- 291 hooks, all found: 222 from the game's own state tables, 69 read one by one. None is "not linked".
- Why the first tool missed 29 of them: the object files of the library are not in Asura's order. `resource.obj` and
  `texture.obj` lie before the state functions here, the resolve code after them. Inside one object file the distances
  are Asura's to the byte, which is the size evidence in the table.
- Wrong in the first tool's `FIXED` class (two of 13): BlockSizeOfGpuFormat and XenonGpu_Initialize.
- Asura's own labels are wrong for two functions, BeginRingBig and XenonGpu_Initialize: what our library has at those
  places does something else than the hook. They are bound here to the functions that do what the hooks do.

## Arguments that differ from Asura's

Every hooked function's argument registers (read before written, through its calls) were listed against the hook.

| Function | Asura | Remember Me | What was done |
|---|---|---|---|
| Resolve 82C503B8 | 6: no DestLevel, slice in r8 | 7: DestLevel r8, DestSliceOrFace r9 | `RememberMe_D3DDevice_Resolve_hook` |
| ClearF 82C5D5C8 | no stencil | stencil in r8 | the raw hook passes r8 |
| Swap 82C55BF8 | hook has 3 | 2: no pParameters, r5 is left over | `RememberMe_D3DDevice_Swap_hook` passes 0 |

- Resolve's callers pass flags 0, 4 or an exponent in the top 6 bits, never the clear flags 0x100 / 0x200, so the
  dropped clear colour, Z and stencil do not matter.
- Registers our functions read that no hook takes: SetTexture r6 and SetStreamSource r8, the 64-bit pending masks (the
  native setters make their own). CreateTexture does not read r9 (the pool), nor does the hook.

## Device offsets

The allocation is 0x6080 in both. Every offset literal of `renut_engine/gpu` from 0x2780 on was looked up in our library.
The unconfirmed two are there: viewport 0x32E0 (stored by 82C4CCE0) and stream sources 0x3224 (82C49D80, which compares a
resource with every bound one and so names 0x2FD0, 0x320C, 0x3210, 0x3220, 0x3224, 0x3278, 0x330C and 0x3310 at once).

Different from asura-nx, changed in `d3d/hooks/device.cpp`:

| Field | asura-nx | Remember Me | Where |
|---|---|---|---|
| display width, height | 55B8, 55BC | 55C0, 55C4 | 82C64510 after VdQueryVideoMode |
| width again, refresh rate | 55C0, 55C4 | 55C8, 55CC | 82C64510 |
| "fences are not written at once" word | 55B0 | 55B4 | 82C52498 |

Not seen as literals, left as they are:
- 28C0, 3684, 36DC: inside blocks whose start and neighbours are confirmed (window packet, presentation parameters).
- 3318, 3328, 332C, 3348, 34FC, 3500, 3510, 3514: predicated tiling and command buffer recording. No library function
  stores the tile count (3344) or the tiling surfaces (3330), so BeginTiling is not linked, and its hook stays unhooked.

## Library functions the game calls that have no hook

They run as the game's code, as their counterparts do in asura-nx, except the first two, which Asura does not link:
- 82C4C1A0 Lock3DSurface: goes through LockSurface, which is hooked.
- 82C5D560 Clear (no rect): converts the colour and calls ClearF, which is hooked.
- 82C54EE8 SynchronizeToPresentationInterval, called before the last Resolve and Swap of a frame. Renut has a body for it
  (`D3D_SynchronizeToPresentationInterval_hook`, unhooked in asura-nx too). **First suspect if the game hangs at the end
  of a frame.**
- 82C59D80 / 82C59E20 / 82C5A080: query create, release, issue. 82C4A6A0: cache invalidation of a range.
  82C58CC8: shader constants. 82C4FD80: one register word. 82C5DCC0: data cache flush.
- The game also stores a swap callback itself, 82A0EB70 at device + 0x360C (in 82A0EC08). Nothing in Renut reads that
  field, so the callback will not run. Not looked into: whether the game waits for it.

## Hook table

The 222 state functions are in `remember-me-hook-map.json` only (class `TABLE`).

<!-- hook table: tools/rm_hook_remap.py -->

| Name | Remember Me | Asura | Tool class, verdict | Evidence |
|---|---|---|---|---|
| D3DResource_Destroy_hook | 82C493C8 | 82990150 | NONE, found | switch on Common & 0xF, frees the HiZ owner word 83A6E208; only Release calls it; size 0x2F8 = Asura |
| LockResource_hook | 82C496C0 | 82990448 | NEAR, corrected | called by LockSurface as (resource, 14, level, base, mip, address, size, flags, stack+84); size 0x320 = Asura |
| D3D_UnlockResource_hook | 82C499E0 | 82990768 | NONE, found | flushes the BaseFlush / MipFlush ranges (+0x14, +0x18), then atomic Common -= 0x100; 46 game callers; size 0x158 |
| D3DResource_AddRef_hook | 82C49BF8 | 82990980 | NEAR, corrected | calls itself for a parent resource; GetSurfaceLevel calls it on the texture; size 0x78 = Asura |
| D3DResource_Release_hook | 82C49C70 | 829909F8 | NEAR, corrected | calls itself and Destroy; 94 game callers; size 0x80 = Asura |
| D3DResource_GetType_hook | 82C49CF0 | 82990A78 | NONE, found | returns 16 / 17 / 18 / 19 / 20 (volume, volume, cube, array, line) from the header |
| Asura_D3DDevice_BeginExport_hook | 82C4A350 | 829910D8 | NEAR, corrected | stores 2898, 3658, 3654, 3650 (the export fields of d3d_native_state.cpp); size 0x120 = Asura |
| Asura_D3DDevice_EndExport_hook | 82C4A470 | 829911F8 | NEAR, corrected | clears 2898, sets Fence and ReadFence, 3650 -= 1, 3654 = 0 |
| D3D_XenonGpu_Initialize_hook | 82C69AA0 | 829915C0 | FIXED, corrected | Asura's label is wrong: the function at that place (82C4C840) only writes predication and the clip to the ring. 82C69AA0 stores every value the hook stores (2FD8, 28BC = 20002000, 29D4 = FF000 ... 2B24 = E) |
| D3D_SetSurfaceInfo_hook | 82C4C968 | 829916E8 | FIXED, confirmed | stores SurfaceInfo 2880, 29BC and the scissor rect 32FC; SetRenderTarget and SetDepthStencilSurface call it |
| D3D_SetSurfaceClip_hook | 82C4C9F8 | 82991778 | FIXED, confirmed | five integer arguments; stores nothing in the device, ring only; SetScissorRect calls it |
| D3D_SetViewport_hook | 82C4CCE0 | 82991A60 | FIXED, confirmed | device and f1-f6; stores 32E0-32F8 and the register scales 2908-291C |
| D3DDevice_SetScissorRect_hook | 82C4F250 | 82993FD0 | FIXED, confirmed | stores 32FC-3308 and 28C4 / 28C8; reads ScissorTestEnable 3000 |
| D3DDevice_SetViewport_hook | 82C4F348 | 829940C8 | FIXED, confirmed | four integers to float and two floats of a D3DVIEWPORT9, then SetViewport 82C4CCE0 |
| D3DDevice_SetStreamSource_hook | 82C4F3C8 | 82994148 | FIXED, confirmed | stores the stride / 4 at 3268, compares it with the declaration strides 2FE8 |
| D3DDevice_SetIndices_hook | 82C4F4E8 | 82994268 | FIXED, confirmed | stores 320C |
| D3DDevice_SetRenderTarget_hook | 82C4F578 | 829942F8 | FIXED, confirmed | stores Color0Info 2884 and ColorMask 28DC; InitializePresentationParameters passes (device, 0, surface) |
| D3DDevice_SetDepthStencilSurface_hook | 82C4F908 | 82994688 | FIXED, confirmed | stores 3220, 2888, 2940, 2934 |
| D3DDevice_SetGammaRamp_hook | 82C4FBE0 | 82994960 | FIXED, confirmed | InitializePresentationParameters calls it with the 256-entry ramp; stores 5F30, 42DC |
| D3DDevice_SetPWLGamma_hook | 82C4FCB0 | 82994A30 | FIXED, confirmed | InitializePresentationParameters calls it with the 128-segment ramp; stores 5F30, 42DC |
| BlockSizeOfGpuFormat_hook | 82C4A838 | 82994B58 | FIXED, corrected | the tool's 82C4FDD8 was wrong (a helper of 82C4FF48); (format, &width, &height), called by every layout function; size 0x98 = Asura |
| AlignTextureDimensions_hook | 82C4A958 | 82994C78 | NEAR, corrected | seven arguments, calls BlockSizeOfGpuFormat; FindTextureSize calls it; size 0x120 = Asura |
| FindTextureSize_hook | 82C4AA78 | 82994D98 | NONE, found | 14 arguments of which the 10th is not read, as the hook says; format table 82268B08; size 0x380 = Asura |
| GetGpuTextureDimensions_hook | 82C4AE90 | 829951B0 | NEAR, corrected | (fetch constant, &width, &height, &depth); size 0xA0 = Asura |
| LevelLayout_hook | 82C4B088 | 829953A8 | NONE, found | seven arguments; Get2DSurfaceDesc and Get3DSurfaceDesc call it; size 0x3D0 = Asura |
| Get2DSurfaceDesc | 82C4B458 | 82995778 | NONE, found | Surface_GetDesc calls it as (parent texture, level, desc); size 0x100 = Asura |
| Get3DSurfaceDesc | 82C4B558 | 82995878 | NONE, found | Volume_GetDesc (82C4C668) calls it and then sets type 16; size 0x100 = Asura |
| SubresourceLayout_hook | 82C4B658 | 82995978 | NONE, found | eleven arguments (stack 84, 92, 100) in the order LockSurface passes them; size 0x480 = Asura |
| D3D_LockSurface_hook | 82C4BAD8 | 82995DF8 | NONE, found | SubresourceLayout, then LockResource; all eight arguments land where the hook has them; size 0xC0 = Asura |
| D3D_Lock2DSurface_hook | 82C4BB98 | 82995EB8 | NONE, found | LockSurface, then pitch and address + rect offset into D3DLOCKED_RECT; size 0x90 = Asura |
| SetTextureHeader_hook | 82C4BC28 | 82995F48 | NONE, found | CreateTexture passes its 14 arguments in the order of the hook (stack 84-124); size 0x2F8 = Asura |
| Asura_SetSurfaceHeader_hook | 82C4BF20 | 82996240 | NEAR, corrected | CreateSurface passes (width, height, format, msaa, parameters, surface, &edram, &hiz) |
| D3DTexture_GetSurfaceLevel_hook | 82C4C268 | 82996590 | NEAR, corrected | the tool's 82C51738 was wrong; (texture, level): allocates a 48-byte surface, stores the parent at +0x18, AddRef on it |
| D3DDevice_CreateTexture_hook | 82C4C348 | 82996668 | NONE, found | allocates a 52-byte header, SetTextureHeader, then the base and mip memory; type in r10, pool (r9) not read; size 0x120 = Asura |
| D3DDevice_CreateSurface_hook | 82C4C468 | 82996788 | NONE, found | allocates a 48-byte header, SetSurfaceHeader, then EDRAM; size 0x168 = Asura |
| D3DSurface_GetDesc_hook | 82C4C5D0 | 829968F0 | NONE, found | (surface, desc): format +0x28, size +0x24, msaa +0x18, or the parent texture level |
| D3DDevice_SetTexture_hook | 82C4C6B0 | 829969D0 | NONE, found | indexes 3278 + 4 * sampler and fetch constant 480 + 24 * sampler; merges 3044 / 305E; r6 = the pending mask |
| BeginRingBig_hook | 82C51428 | 82996C20 | NONE, found | Asura's label is wrong: the function at that place (82C514E8) takes a segment list, not the device. 82C51428 is (device, count): m_pRing + 4 * count against m_pRingLimit, KickOff, returns m_pRing |
| RingBufferDeviceAllocate_hook | 82C517F0 | 82996F28 | RUN, confirmed | (device, flags, &size, alignment); ring fields 3BD0-3BE4; AllocateInlineData calls it with flags 1 |
| AllocateInlineData_hook | 82C51A20 | 82997158 | RUN, confirmed | (device, dwords, alignment): dwords * 4, then RingBufferDeviceAllocate; null while Flags1 & 0x20 |
| KickOff_hook | 82C52A08 | 82998140 | RUN, confirmed | 60 callers in the library, all "m_pRing > m_pRingGuarantee"; returns m_pRing |
| BlockOnFence_hook | 82C52B08 | 82998240 | RUN, confirmed | compares the fence with 2B1C and *2B10, kicks unless InKickOff 3520 or r6 |
| D3DDevice_BlockUntilIdle_hook | 82C52F18 | 82998650 | RUN, confirmed | cache flush packet, then BlockOnFence(device, FenceTag, 4, 0) |
| D3DDevice_BlockOnFence_hook | 82C52F98 | 829986D0 | RUN, confirmed | (fence): the device from VdGlobalDevice, then BlockOnFence |
| IsFencePending_hook | 82C53000 | 82998738 | RUN, confirmed | (fence): the device from VdGlobalDevice, 2B1C against *2B10, returns 0 / 1 |
| D3DDevice_SetRingBufferParameters_hook | 82C53090 | 829987C8 | RUN, confirmed | the only caller of VdInitializeRingBuffer |
| D3DDevice_BeginVertices_hook | 82C53488 | 82998BC0 | RUN, confirmed | (device, primitive, count, stride); stores 3614 = kDeviceOffsetVerticesRingEnd |
| raw hook | 82C53948 | 82999080 | RUN, confirmed | r6 * r9 = vertex bytes, r8 & 4 = 32-bit indices, r7 index count, r10 and stack 84 the two outputs: as the raw hook |
| D3DDevice_DrawVertices_hook | 82C53E88 | 829995C0 | RUN, confirmed | (device, primitive, start, count) |
| Asura_D3DDevice_DrawIndexedVertices_hook | 82C542A0 | 829999D8 | RUN, confirmed | (device, primitive, start, count); the only draw that reads the index buffer 320C |
| Asura_D3DDevice_DrawTessellatedVertices_hook | 82C54718 | 82999E50 | RUN, confirmed | (device, primitive, start, count); sets the tessellation mode 2974 and the per-primitive words 2988-29A0 |
| RememberMe_D3DDevice_Swap_hook | 82C55BF8 | 8299B330 | RUN, confirmed | the only caller of VdSwap; stores 4248, 2B30, 3BF0 |
| Asura_D3DVertexShader_Bind_hook | 82C586C0 | 8299DE78 | RUN, confirmed | (shader, declaration, strides, pixel shader): declaration +0x1C max stream, strides / 4 to bytes, r6 + 0x40 |
| D3D_CleanupGprAllocationSetup_hook | 82C58A20 | 8299E1D8 | RUN, confirmed | SetShaderGPRAllocation ends in it |
| XGRegisterPixelShader_hook | 82C58DA0 | 8299E558 | RUN, confirmed | writes exactly what the hook writes: 7, 1, FFFF0000, physical at +0x18 |
| D3DDevice_SetPixelShader_hook | 82C58DD8 | 8299E590 | RUN, confirmed | stores 330C |
| XGRegisterVertexShader_hook | 82C58F98 | 8299E750 | RUN, confirmed | clears 0x368 bytes; 6, 1, FFFF0000, physical at +0x20; container at +0x368 |
| D3DDevice_SetVertexShader_hook | 82C59090 | 8299E848 | RUN, confirmed | stores 3310 |
| raw hook | 82C59260 | 8299EA18 | RUN, confirmed | (elements, declaration): counts 12-byte elements to stream 0xFF, copies them to +0x34 |
| D3DDevice_SetShaderGPRAllocation_hook | 82C59350 | 8299EB08 | RUN, confirmed | 0, 0 becomes 64, 64; flag 1; stores 2B28 with the bit fields of the hook |
| Asura_Direct3D_CreateDevice_hook | 82C59900 | 8299F0B8 | RUN, confirmed | one argument; allocates 0x6080, flags 0C000001 at 5F48, device pointer to 83A6D774 |
| D3D_CDevice_Uninitialize_hook | 82C599E8 | 8299F1A0 | RUN, confirmed | CreateDevice's failure path calls it; releases the device block |
| D3D_InvalidateConstants_hook | 82C59A70 | 8299F228 | RUN, confirmed | one event packet, then Flags1 &= 0xFB, as native::InvalidateConstants |
| raw hook | 82C5A330 | 8299FAE8 | RUN, confirmed | (query, data): query type at +4, fence at +0x18 against 2B10 / 2B1C, D3DERR 8876086A when not issued |
| D3DDevice_SetScreenExtentQueryMode_hook | 82C5A690 | 8299FE48 | RUN, confirmed | inserts the mode into 2B24 at bit 12, 2 bits, as the hook |
| raw hook | 82C5D5C8 | 829A2D08 | NEAR, corrected | the tool's 82C5D560 is D3DDevice_Clear, which converts the colour and calls this one; 22 game callers; default rect from the bound surface; Z read only with flag 0x10 |
| RememberMe_D3DDevice_Resolve_hook | 82C503B8 | 829A3420 | NEAR, corrected | the tool's 82C5DCC0 is the data cache flush (and 82C5E6A0 stores no copy register); this one stores RB_COPY_* 2A18-2A2C, 1052 instructions; the game calls it right before Swap with the front buffer |
| D3D_InitializeApiState_hook | 82C64230 | 829AAF80 | NEAR, corrected | the tool's 82C65800 was wrong; stores the default declaration 3118-3160 as the hook; walks both state tables |
| D3D_InitializePresentationParameters_hook | 82C64510 | 829AB260 | NONE, found | VdQueryVideoMode, front / back / depth surfaces at 3B80 / 3B84 / 3B7C, 0x7C bytes to 367C |

| Not hooked, or data | Remember Me | Asura | Evidence |
|---|---|---|---|
| import slot of VdGlobalDevice | 820009F0 | 820009EC | IsFencePending, process type other than 2 |
| the GPU format table | 82268B08 | 821C2928 | indexed by format * 2 in six texture functions; 3020 at format 6 |
| the full D3DVIEWPORT9 | 82268B88 | 821C29A8 | the data is 0, 0, FFFF, FFFF, 0.0, 1.0; format table + 0x80 as in Asura |
| CBlocker_Check, unhooked | 82C49C18 | 829909A0 | not a function: inside AddRef, as in Asura |
| D3D_ResetAllState, unhooked | 82C4A670 | 829913F8 | not a function: inside EndExport, as in Asura |
| GetMaxMipLevels, unhooked | 82C4A8D0 | 82994D10 | arithmetic only |
| GetTextureDimensions, unhooked | 82C4ADF8 | 82995118 | reads the texture header only |
| GetMipTailLevelOffsetCoords, unhooked | 82C4AF30 | 82995250 | arithmetic only |
| D3DBaseTexture_GetLevelCount, unhooked | 82C4C190 | 82996580 | four instructions, reads the texture header only |
| D3DSurface_LockRect, unhooked | 82C4C628 | 82996948 | not a function: inside GetDesc, as in Asura |
| SetScalerParameters, comment only | 82C62270 | 829A8FC0 | 14 words to 3730, Flags2 |= 0x10 |
| InitializeHardwareDevice, comment only | 82C64D48 | 829ABA98 | CreateDevice calls it |
| GetCurrentThreadId | 82F7C180 | 82B6A310 | lwz r11,256(r13); lwz r3,332(r11); blr |
| XMemFree | 82F859B8 | 82B73D00 | (address, attributes): bit 31 to MmFreePhysicalMemory |
| render state table | 839E8248 | 831FE158 | InitializeApiState; state 10 at 839E82C0 |
| render state table, state 10 | 839E82C0 | 831FE1D0 | found by its 90 setter spacings |
| sampler state table | 839E8708 | 831FE618 | InitializeApiState; found by its 19 setter spacings |
| global qword copied to device + 2B00 | 839FAA20 | 83212C38 | CreateDevice |
| XPhysicalAlloc drops large pages | 83A10698 | 832269D4 | 82F7C978 clears 0x20000000 while it is set |
| the game's device pointer | 83A6D774 | 83283A70 | CreateDevice stores it; the game loads r3 from it for every call |
| HiZ owner word | 83A6E208 | 83284518 | CreateSurface sets it, Destroy clears it |
| skip the export NaN vertex | 83A83D14 | 83297914 | 82C49E70, which BeginExport calls for the first export |
| skip the export 512 pixels | 83A83D18 | 83297918 | 82C49FC8, which EndExport calls for the last export |

<!-- end of hook table -->

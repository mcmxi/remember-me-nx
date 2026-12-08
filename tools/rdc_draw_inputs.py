# remember-me-nx (2026-12-08): everything one draw's pixel shader reads, for comparing the same draw in two captures (PC and
# Ryujinx): textures (format, view format, swizzle, mips, the mean of mips 0 and 3), samplers, constant buffers (inputs_N.bin)
# and the shader's disassembly. Run inside qrenderdoc (tools/rdc_run.ps1). RDC_EVENTS = "1414,4040". Writes inputs.txt.
import os, struct, traceback
import renderdoc as rd
OUT = os.environ["RDC_OUT"]
log = open(os.path.join(OUT, "inputs.txt"), "w")
def say(*p):
    log.write(" ".join(str(x) for x in p) + "\n"); log.flush()
try:
    cap = rd.OpenCaptureFile(); cap.OpenFile(os.environ["RDC_IN"], "", None)
    st, c = cap.OpenCapture(rd.ReplayOptions(), None)
    tex = {t.resourceId: t for t in c.GetTextures()}
    S = rd.ShaderStage.Pixel
    for e in [int(x) for x in os.environ["RDC_EVENTS"].split(",")]:
        c.SetFrameEvent(e, True); p = c.GetPipelineState()
        say("== event", e, "ps", p.GetShader(S))
        smp = p.GetSamplers(S)
        for u in p.GetReadOnlyResources(S, True):
            d = u.descriptor; t = tex.get(d.resource)
            if not t: continue
            sw = "".join(str(x).split(".")[-1][0] for x in (d.swizzle.red, d.swizzle.green, d.swizzle.blue, d.swizzle.alpha))
            lo, hi = c.GetMinMax(d.resource, rd.Subresource(0, d.firstSlice, 0), rd.CompType.Typeless)
            m = min(t.mips - 1, max(0, t.mips - 1))
            v = c.PickPixel(d.resource, 0, 0, rd.Subresource(m, d.firstSlice, 0), rd.CompType.Typeless).floatValue
            say(" tex", u.access.index, u.access.arrayElement, str(d.resource).split("::")[-1], "%dx%dx%d" % (t.width, t.height, t.depth), "arr", t.arraysize,
                "img", t.format.Name(), "view", d.format.Name(), "sw", sw, "mips", d.firstMip, d.numMips, "of", t.mips,
                "min", " ".join("%.3f" % x for x in lo.floatValue), "max", " ".join("%.3f" % x for x in hi.floatValue),
                "lastmip", " ".join("%.4f" % x for x in v))
        for u in smp:
            s = u.sampler
            say(" smp", u.access.index, u.access.arrayElement, s.filter.minify, s.filter.magnify, s.filter.mip, "aniso", s.maxAnisotropy,
                "lod", s.minLOD, s.maxLOD, "bias", s.mipBias, s.addressU, s.addressV, "srgb", s.srgbBorder)
        for i, u in enumerate(p.GetConstantBlocks(S)):
            d = u.descriptor; b = bytes(c.GetBufferData(d.resource, d.byteOffset, min(d.byteSize, 65536)))
            open(os.path.join(OUT, "cb_%d_%d.bin" % (e, i)), "wb").write(b)
            say(" cb", i, "bind", u.access.index, u.access.arrayElement, "size", d.byteSize, "offset", d.byteOffset)
        refl = p.GetShaderReflection(S); pipe = p.GetGraphicsPipelineObject()
        for tname in c.GetDisassemblyTargets(True)[:1]:
            open(os.path.join(OUT, "ps_%d.txt" % e), "w").write(c.DisassembleShader(pipe, refl, tname))
        say(" debug", refl.debugInfo.compiler, len(refl.rawBytes)); open(os.path.join(OUT, "ps_%d.spv" % e), "wb").write(bytes(refl.rawBytes))
    say("done")
except Exception:
    say("ERROR", traceback.format_exc())
log.close(); os._exit(0)

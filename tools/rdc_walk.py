# remember-me-nx (2026-12-07): for each draw in RDC_FIRST..RDC_LAST, the raw float values of its colour target before and
# after and of every pixel-shader texture at fixed relative points (run inside qrenderdoc, tools/rdc_run.ps1).
# RDC_POINTS = "0.5,0.3;0.1,0.1" (relative x,y). Writes walk.txt.
import os, traceback
import renderdoc as rd
OUT = os.environ["RDC_OUT"]
F, L = int(os.environ["RDC_FIRST"]), int(os.environ["RDC_LAST"])
PTS = [tuple(float(c) for c in p.split(",")) for p in os.environ.get("RDC_POINTS", "0.5,0.3;0.7,0.85").split(";")]
log = open(os.path.join(OUT, "walk.txt"), "w")
def say(*p):
    log.write(" ".join(str(x) for x in p) + "\n"); log.flush()
def flat(a, o):
    for x in a:
        o.append(x); flat(x.children, o)
    return o
try:
    cap = rd.OpenCaptureFile(); cap.OpenFile(os.environ["RDC_IN"], "", None)
    st, c = cap.OpenCapture(rd.ReplayOptions(), None)
    tex = {t.resourceId: t for t in c.GetTextures()}
    def vals(rid):
        t = tex.get(rid)
        if not t: return "?"
        r = []
        for x, y in PTS:
            v = c.PickPixel(rid, int(x * t.width), int(y * t.height), rd.Subresource(0, 0, 0), rd.CompType.Typeless).floatValue
            r.append("(" + " ".join("%.4g" % k for k in v) + ")")
        return "%s %dx%d %s %s" % (str(rid).split("::")[-1], t.width, t.height, t.format.Name(), " ".join(r))
    for a in flat(c.GetRootActions(), []):
        if not (F <= a.eventId <= L) or not (a.flags & (rd.ActionFlags.Drawcall | rd.ActionFlags.Copy | rd.ActionFlags.Clear)): continue
        if not a.flags & rd.ActionFlags.Drawcall:
            say("--", a.eventId, "copy/clear", a.copySource, "->", a.copyDestination); continue
        out = a.outputs[0]
        c.SetFrameEvent(a.eventId - 1, True); before = vals(out)
        c.SetFrameEvent(a.eventId, True)
        p = c.GetPipelineState(); vk = c.GetVulkanPipelineState()
        say("== draw", a.eventId, "n", a.numIndices, "ps", p.GetShader(rd.ShaderStage.Pixel))
        vp = p.GetViewport(0); say("  viewport", vp.x, vp.y, vp.width, vp.height)
        b = vk.colorBlend.blends[0] if len(vk.colorBlend.blends) else None
        if b: say("  blend", b.enabled, b.colorBlend.source, b.colorBlend.destination, b.colorBlend.operation, "a:", b.alphaBlend.source, b.alphaBlend.destination, "mask", b.writeMask, "factor", list(vk.colorBlend.blendFactor))
        say("  before", before); say("  after ", vals(out))
        seen = set()
        for u in p.GetReadOnlyResources(rd.ShaderStage.Pixel, True):
            d = u.descriptor
            if d.resource in seen or d.resource not in tex: continue
            seen.add(d.resource); say("  tex", u.access.index, u.access.arrayElement, d.format.Name(), vals(d.resource))
    say("done")
except Exception:
    say("ERROR", traceback.format_exc())
log.close(); os._exit(0)

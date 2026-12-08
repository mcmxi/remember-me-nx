import os, struct, traceback
import renderdoc as rd
OUT=os.environ["RDC_OUT"]; log=open(os.path.join(OUT,"hex.txt"),"w")
def say(*p): log.write(" ".join(str(x) for x in p)+"\n"); log.flush()
try:
    cap=rd.OpenCaptureFile(); cap.OpenFile(os.environ["RDC_IN"],"",None); st,c=cap.OpenCapture(rd.ReplayOptions(),None)
    for e in [int(x) for x in os.environ["RDC_EVENTS"].split(",")]:
        c.SetFrameEvent(e,True); p=c.GetPipelineState(); say("event",e)
        for i,u in enumerate(p.GetConstantBlocks(rd.ShaderStage.Pixel)):
            d=u.descriptor; b=bytes(c.GetBufferData(d.resource,d.byteOffset,min(d.byteSize,4112)))
            say(" cb",i,d.byteSize)
            for o in range(0,len(b)-15,16):
                w=struct.unpack_from("<4I",b,o)
                if any(w) and (i==2 or o<16*24 or o>=4096): say("  [%d]"%(o//16)," ".join("%08X"%x for x in w),"|"," ".join("%.5g"%x for x in struct.unpack_from("<4f",b,o)))
    say("done")
except Exception: say("ERROR",traceback.format_exc())
log.close(); os._exit(0)

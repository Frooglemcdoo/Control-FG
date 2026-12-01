import sys,re
for path in sys.argv[1:]:
    s=open(path,errors='ignore').read()
    print(f'===== {path} chars={len(s)} has_named={("SpotSegment0" in s)}')
    lines=s.splitlines()
    idx=[i for i,l in enumerate(lines) if 'Projectionx0' in l or 'SpotSegment0xCenter' in l]
    if not idx: idx=[i for i,l in enumerate(lines) if 'traceRay.struct.ShadowHitData' in l]
    if not idx: print('NO ANCHOR'); continue
    a=max(0,idx[0]-40)
    last=[i for i,l in enumerate(lines) if 'SpotVisible3' in l or 'traceRay.struct.ShadowHitData' in l]
    b=min(len(lines),(last[-1] if last else idx[0])+60)
    for i in range(a,b): print(f'{i:6d}| {lines[i][:400]}')

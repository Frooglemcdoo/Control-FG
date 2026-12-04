"""Build paired automatic GI shaders, retaining the accepted R442 combined-load optimization."""
import argparse,hashlib,json,subprocess,sys
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
p=argparse.ArgumentParser();p.add_argument('--dxc',required=True);p.add_argument('--output',default='build');p.add_argument('--assembler');p.add_argument('--regional',action='store_true');p.add_argument('--r495',action='store_true');p.add_argument('--ray-clamp',type=float);p.add_argument('--r495-stages',action='store_true');p.add_argument('--half-res',action='store_true');p.add_argument('--unguided',action='store_true');p.add_argument('--tmin',type=float);p.add_argument('--median',action='store_true');p.add_argument('--trim',action='store_true');p.add_argument('--restir',action='store_true');p.add_argument('--restir-spatial',action='store_true');p.add_argument('--restir-lean',action='store_true');a=p.parse_args()
out=Path(a.output).resolve();out.mkdir(parents=True,exist_ok=True)
secondary=(ROOT/'src/shaders/gi_evaluator_secondary.generated.hlsl').read_text()
if a.regional:
 from gi_secondary_filter import patch
 secondary=patch(secondary)
(out/'gi_auto_secondary.generated.hlsl').write_text(secondary)
lighting=out/'gi-auto-lighting.hlsl';lightingText=((ROOT/('src/shaders/gi_regional_lighting.hlsl' if a.regional else 'src/shaders/gi_auto_lighting.hlsl')).read_text().replace('"gi_evaluator_secondary.generated.hlsl"','"gi_auto_secondary.generated.hlsl"'))
if a.ray_clamp is not None:
 if not (1.0<=a.ray_clamp<=64.0):raise ValueError('ray clamp out of range')
 lighting.write_text('#define GI_RAY_CLAMP %.4ff\n'%a.ray_clamp+lightingText)
 # Unmodified reference, used only to report whether this tree reproduces R495.
 (out/'gi-auto-lighting-unclamped.hlsl').write_text(lightingText)
else:
 lighting.write_text(lightingText)
stages=[('Raygen',ROOT/('src/shaders/gi_regional_raygen.hlsl' if a.regional else 'src/shaders/gi_auto_raygen.hlsl'),'lib_6_3',None),('Lighting',lighting,'cs_6_0','main')]+[(n,ROOT/('src/shaders/gi_regional_target_build.hlsl' if a.regional else 'src/shaders/gi_auto_target_build.hlsl'),'cs_6_0',n) for n in (['Clear','Claim','First','Second','Freeze'] if a.regional else ['Clear','Claim','Accumulate','Freeze'])]
if a.regional:
 (out/'gi_compare_secondary.generated.hlsl').write_text(patch((ROOT/'src/shaders/gi_evaluator_secondary.generated.hlsl').read_text(),paired=True))
 compare=out/'gi-paired-compare.hlsl';compare.write_text((ROOT/'src/shaders/gi_paired_compare.hlsl').read_text().replace('"gi_evaluator_secondary.generated.hlsl"','"gi_compare_secondary.generated.hlsl"'))
 stages.append(('Compare',compare,'cs_6_0','main'))
if a.restir:
 # R497 ReSTIR GI: Lighting variant that also writes the initial reservoir, and
 # the temporal pass. 'Lighting' stays the plain build (fallback, toggle off).
 stages.append(('RestirLighting',lighting,'cs_6_0','main'))
 temporal=out/'gi-restir-temporal.hlsl';temporal.write_text((ROOT/'src/shaders/gi_restir_temporal.hlsl').read_text().replace('"gi_evaluator_secondary.generated.hlsl"','"gi_auto_secondary.generated.hlsl"'))
 stages.append(('Temporal',temporal,'cs_6_0','main'))
 # R499: spatial reuse pass (shades from temporal + neighbour reservoirs).
 spatial=out/'gi-restir-spatial.hlsl';spatial.write_text((ROOT/'src/shaders/gi_restir_spatial.hlsl').read_text().replace('"gi_evaluator_secondary.generated.hlsl"','"gi_auto_secondary.generated.hlsl"'))
 stages.append(('Spatial',spatial,'cs_6_0','main'))
 # R538: native GI despeckle (runs after the game's own 1-ray evaluator).
 stages.append(('Despeckle',ROOT/'src/shaders/gi_native_despeckle.hlsl','cs_6_0','main'))
 # R540: GI history (temporal accumulation before the denoiser/RR).
 stages.append(('History',ROOT/'src/shaders/gi_history.hlsl','cs_6_0','main'))
 # R572: history split for testing (cap only / blend only).
 stages.append(('HistoryCap',ROOT/'src/shaders/gi_history.hlsl','cs_6_0','main'))
 stages.append(('HistoryBlend',ROOT/'src/shaders/gi_history.hlsl','cs_6_0','main'))
 # R546: CHAR GI (tile averages, then smooth/zero GI on character pixels).
 stages.append(('CharTile',ROOT/'src/shaders/gi_char_tile.hlsl','cs_6_0','main'))
 stages.append(('CharApply',ROOT/'src/shaders/gi_char_apply.hlsl','cs_6_0','main'))
 stages.append(('CharClamp',ROOT/'src/shaders/gi_char_clamp.hlsl','cs_6_0','main'))
 # R552 CHAR OVERLAY: hit copy (ray-time bindings) and shade (evaluator bindings).
 stages.append(('CharCopy',ROOT/'src/shaders/gi_char_copy.hlsl','cs_6_0','main'))
 # R555 GI PRE-CLEAN: despeckle + history with an ALL/CHARACTERS gate.
 stages.append(('CharSelect',ROOT/'src/shaders/gi_char_select.hlsl','cs_6_0','main'))
 stages.append(('PrecleanDespeckle',ROOT/'src/shaders/gi_native_despeckle.hlsl','cs_6_0','main'))
 stages.append(('PrecleanHistory',ROOT/'src/shaders/gi_history.hlsl','cs_6_0','main'))
 # R560 GI GLOW: wide, energy-preserving return of clamped light.
 stages.append(('GlowLighting',lighting,'cs_6_0','main'))
 stages.append(('GlowDespeckle',ROOT/'src/shaders/gi_native_despeckle.hlsl','cs_6_0','main'))
 stages.append(('GlowBlur',ROOT/'src/shaders/gi_glow_blur.hlsl','cs_6_0','main'))
 stages.append(('GlowApply',ROOT/'src/shaders/gi_glow_apply.hlsl','cs_6_0','main'))
 charShade=out/'gi-char-shade.hlsl';charShade.write_text((ROOT/'src/shaders/gi_char_shade.hlsl').read_text().replace('"gi_evaluator_secondary.generated.hlsl"','"gi_auto_secondary.generated.hlsl"'))
 stages.append(('CharShade',charShade,'cs_6_0','main'))
arrays=[];manifest={}
for name,source,target,entry in stages:
 binary=out/('gi-auto-'+name.lower()+'.dxil');command=[a.dxc,'-T',target,'-HV','2018','-O3','-WX','-I',str(ROOT/'src/shaders')]+(['-D','GI_HALF_RES=1'] if a.half_res else [])+(['-D','GI_UNGUIDED=1'] if a.unguided else [])+(['-D','GI_RAY_TMIN=%.5ff'%a.tmin] if a.tmin else [])+(['-D','GI_RAY_CLAMP_MEDIAN=1'] if a.median else [])+(['-D','GI_RAY_CLAMP_TRIM=1'] if a.trim else [])+(['-D','GI_PRECLEAN_CHAR=1'] if name.startswith('Preclean') else [])+(['-D','GI_HISTORY_NO_BLEND=1'] if name=='HistoryCap' else [])+(['-D','GI_HISTORY_NO_CAP=1'] if name=='HistoryBlend' else [])+(['-D','GI_GLOW=1'] if name in ('GlowLighting','GlowDespeckle') else [])+(['-D','GI_RESTIR=1'] if name in ('RestirLighting','Temporal','Spatial') else [])+(['-D','GI_RESTIR_SPATIAL=1'] if a.restir_spatial and name=='Temporal' else [])+(['-D','GI_RESTIR_LEAN=1'] if a.restir_lean and name in ('RestirLighting','Temporal','Spatial') else [])+[str(source),'-Fo',str(binary)]
 if entry:command+=['-E',entry]
 subprocess.run(command,check=True)
 if name=='Lighting' and a.r495:
  binary.write_bytes((ROOT/'research/gi-r495/lighting.dxil').read_bytes())
 elif name=='Lighting' and a.assembler:
  reference=binary.with_name('gi-auto-lighting-reference.dxil');reference.write_bytes(binary.read_bytes())
  subprocess.run([sys.executable,str(ROOT/'tools/gi_evaluator_loads.py'),'--dxc',a.dxc,'--assembler',a.assembler,'--input',str(reference),'--output',str(binary)],check=True)
 if name=='Compare':
  dump=subprocess.check_output([a.dxc,'-dumpbin',str(binary)],text=True)
  for forbidden in ('dx.op.textureStore','dx.op.traceRay','dx.op.atomicBinOp','dx.op.atomicCompareExchange'):
   if forbidden in dump:raise RuntimeError('Comparison shader contains forbidden side effect: '+forbidden)
 data=binary.read_bytes();assert data[:4]==b'DXBC'
 arrays.append('inline constexpr unsigned char k'+name+'[]={'+','.join(map(str,data))+'};')
 manifest[name]={'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()}
if a.r495_stages:
 pinned=json.loads((ROOT/'research/gi-r495/manifest.json').read_text())
 for name in manifest:
  if name!='Lighting' and manifest[name]!=pinned[name]:raise ValueError('R495 GI stage differs: '+name)
 if a.ray_clamp is not None:
  sha=lambda q:hashlib.sha256(q.read_bytes()).hexdigest()
  ref=out/'gi-auto-lighting-unclamped.dxil'
  subprocess.run([a.dxc,'-T','cs_6_0','-HV','2018','-O3','-WX','-I',str(ROOT/'src/shaders'),str(out/'gi-auto-lighting-unclamped.hlsl'),'-Fo',str(ref),'-E','main'],check=True)
  plain=sha(ref);fast=None
  if a.assembler:
   fastPath=out/'gi-auto-lighting-unclamped-fast.dxil'
   subprocess.run([sys.executable,str(ROOT/'tools/gi_evaluator_loads.py'),'--dxc',a.dxc,'--assembler',a.assembler,'--input',str(ref),'--output',str(fastPath)],check=True);fast=sha(fastPath)
  want=pinned['Lighting']['sha256']
  print('R495_LIGHTING_IDENTITY plain_matches=%d fast_matches=%d plain=%s fast=%s pinned=%s'%(plain==want,fast==want,plain,fast,want))
  if plain==want:
   # R495 shipped the plain compile: rebuild the clamped Lighting the same way.
   clamped=out/'gi-auto-lighting.dxil'
   subprocess.run([a.dxc,'-T','cs_6_0','-HV','2018','-O3','-WX','-I',str(ROOT/'src/shaders'),str(lighting),'-Fo',str(clamped),'-E','main'],check=True)
   data=clamped.read_bytes();manifest['Lighting']={'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()}
   index=[i for i,(n,_,_,_) in enumerate(stages) if n=='Lighting'][0]
   arrays[index]='inline constexpr unsigned char kLighting[]={'+','.join(map(str,data))+'};'
   print('R495_RAY_CLAMP parity=plain_compile')
  elif fast!=want:
   print('R495_RAY_CLAMP parity=UNMATCHED (Lighting source/toolchain differs from pinned R495)')
  print('R495_RAY_CLAMP k=%.4f lighting_sha256=%s'%(a.ray_clamp,manifest['Lighting']['sha256']))
if a.r495 and manifest!=json.loads((ROOT/'research/gi-r495/manifest.json').read_text()):
 raise ValueError('The R495 baseline GI shader set differs')
(out/'gi_auto.generated.h').write_text('#pragma once\nnamespace gi_auto_shader {\n'+'\n'.join(arrays)+'\n}\n')
(out/'gi-auto-manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')

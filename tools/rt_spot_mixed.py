"""R526 (R525 rule widened): mixed spotlight rays (emitter first, cone-apex projection fallback).

Starts from the hash-locked projection shader with its accepted centered-ray
reuse (one spot trace). Adds one emitter-targeted trace in front of it:

* emitter unblocked            -> lit (emitter accuracy)
* emitter blocked nearer than
  the receiver->apex distance  -> real shadow (emitter blocker)
* emitter blocked in the half of
  the ray nearest the light, or
  beyond the apex distance     -> enclosure around a hidden light: the original
                                  projection trace decides (second ray only here)
  (R525 used only the apex test; in the Panopticon the apex sits behind the
  light, so enclosure walls never qualified.)

The projection ray, clipping, sample aggregation, handlers and point ray are
unchanged. Only the four occlusion compares switch to the chosen segment max.
"""
import argparse, base64, hashlib, json, re, subprocess
from pathlib import Path
from rt_spot_centered_reuse import reuse_centered_rays, TRACE

EXIT_LABEL = '%"\\01?internal.makeOrthonormalBasis@@YAXV?$vector@M$02@@AIAV1@1@Z.exit"'


def emitter_center_names(full_source):
    names = []
    for axis, receiver in (('x', '%.i0275'), ('y', '%.i1276'), ('z', '%.i2277')):
        m = re.search(rf'  %SpotSegment0{axis}Center = fsub fast float (%\d+), {re.escape(receiver)}\n', full_source)
        assert m, f'Emitter center {axis} not found in emitter shader'
        names.append(m.group(1))
    return names


def definition(source, name):
    m = re.search(rf'^  {re.escape(name)} = .*$', source, re.M)
    assert m, f'{name} undefined'
    return m.group(0).split(';')[0].rstrip()


def mix(source, full_source):
    centers = emitter_center_names(full_source)
    # The projection shader was derived from the emitter shader; the emitter
    # position values must still be defined identically.
    for name in centers:
        assert definition(source, name) == definition(full_source, name), f'{name} diverged'
    store = '  store float %SpotSegment0Max, float* %249, align 8\n'
    handle_match = re.search(r'^  %250 = call %dx\.types\.Handle @dx\.op\.createHandleForLib\.struct\.RaytracingAccelerationStructure\(.*\n', source, re.M)
    assert handle_match
    handle = handle_match.group(0)
    rays = [l + '\n' for l in source.splitlines() if l.startswith(TRACE)]
    assert len(rays) == 2, 'Expected one spot and one point trace after reuse'
    ray = rays[0]
    assert '%SpotSegment0Max' in ray and '%struct.ShadowHitData* nonnull %11)' in ray
    load = '  %251 = load float, float* %249, align 8\n'
    block = store + handle + ray + load
    assert source.count(block) == 1, 'Segment 0 trace block changed shape'

    emit = []
    for axis, center, receiver in zip('xyz', centers, ('%.i0275', '%.i1276', '%.i2277')):
        p = f'%SpotMixEmit{axis}'
        emit += [
            f'  {p}Center = fsub fast float {center}, {receiver}',
            f'  {p}A = fadd fast float {p}Center, %SpotSegment0{axis}OffsetX',
            f'  {p} = fadd fast float {p}A, %SpotSegment0{axis}OffsetY',
            f'  {p}Squared = fmul fast float {p}, {p}',
        ]
    emit += [
        '  %SpotMixEmitXY = fadd fast float %SpotMixEmitxSquared, %SpotMixEmitySquared',
        '  %SpotMixEmitXYZ = fadd fast float %SpotMixEmitXY, %SpotMixEmitzSquared',
        '  %SpotMixEmitLength = call float @dx.op.unary.f32(i32 24, float %SpotMixEmitXYZ)  ; Sqrt(value)',
        '  %SpotMixEmitNonzero = fcmp fast ogt float %SpotMixEmitLength, 0.000000e+00',
        '  %SpotMixEmitDivisor = select i1 %SpotMixEmitNonzero, float %SpotMixEmitLength, float 1.000000e+00',
        '  %SpotMixEmitMax = fmul fast float %SpotMixEmitLength, 0x3FEFFFFE00000000',
    ]
    for axis, fallback in (('x', '0.000000e+00'), ('y', '0.000000e+00'), ('z', '1.000000e+00')):
        emit += [
            f'  %SpotMixEmit{axis}Normalized = fdiv fast float %SpotMixEmit{axis}, %SpotMixEmitDivisor',
            f'  %SpotMixEmit{axis}Direction = select i1 %SpotMixEmitNonzero, float %SpotMixEmit{axis}Normalized, float {fallback}',
        ]
    emit_ray = ray
    for axis in 'xyz':
        emit_ray = emit_ray.replace(f'%SpotSegment0{axis}Direction', f'%SpotMixEmit{axis}Direction')
    emit_ray = emit_ray.replace('%SpotSegment0Max', '%SpotMixEmitMax')
    assert emit_ray != ray and '%SpotSegment0' not in emit_ray
    replacement = handle + '\n'.join(emit) + '\n' + \
        '  store float %SpotMixEmitMax, float* %249, align 8\n' + emit_ray + \
        '  %SpotMixEmitHit = load float, float* %249, align 8\n' + \
        '  %SpotMixEmitBlocked = fcmp fast olt float %SpotMixEmitHit, %SpotMixEmitMax\n' + \
        '  %SpotMixNearBlocker = fcmp fast olt float %SpotMixEmitHit, %SpotSegment0Max\n' + \
        '  %SpotMixFarBlocker = xor i1 %SpotMixNearBlocker, true\n' + \
        '  %SpotMixLightSide = fmul fast float %SpotMixEmitMax, 5.000000e-01\n' + \
        '  %SpotMixNearLight = fcmp fast oge float %SpotMixEmitHit, %SpotMixLightSide\n' + \
        '  %SpotMixFallback = or i1 %SpotMixFarBlocker, %SpotMixNearLight\n' + \
        '  %SpotMixNeedProjection = and i1 %SpotMixEmitBlocked, %SpotMixFallback\n' + \
        '  br i1 %SpotMixNeedProjection, label %SpotMixProjection, label %SpotMixJoin\n\n' + \
        'SpotMixProjection:\n' + store + ray + '  br label %SpotMixJoin\n\n' + \
        'SpotMixJoin:\n' + load + \
        '  %SpotMixFinalMax = select i1 %SpotMixNeedProjection, float %SpotSegment0Max, float %SpotMixEmitMax\n'
    source = source.replace(block, replacement)
    # Radii are zero (asserted by the reuse transform), so every sample reads
    # the one payload; compare each against the max of the ray that wrote it.
    for i in range(4):
        hit = '%251' if i == 0 else f'%SpotSample{i}Hit'
        old = f'  %SpotOccluded{i} = fcmp fast olt float {hit}, %SpotSegment{i}Max\n'
        assert source.count(old) == 1, old
        source = source.replace(old, f'  %SpotOccluded{i} = fcmp fast olt float {hit}, %SpotMixFinalMax\n')
    # The block that falls through to .loopexit32 is now SpotMixJoin.
    lines = source.splitlines(keepends=True)
    start = next(i for i, l in enumerate(lines) if l.startswith('.loopexit32:'))
    changed = 0
    for i in range(start + 1, len(lines)):
        if not lines[i].strip() or not re.match(r'  %\S+ = phi ', lines[i]):
            break
        if EXIT_LABEL in lines[i]:
            lines[i] = lines[i].replace(EXIT_LABEL, '%SpotMixJoin'); changed += 1
    assert changed == 2, f'Expected two phis to retarget, got {changed}'
    lines[start] = '.loopexit32:\n'  # stale preds comment
    source = ''.join(lines)
    assert sum(l.startswith(TRACE) for l in source.splitlines()) == 3
    return source


def main():
    p = argparse.ArgumentParser(); p.add_argument('--dxc', required=True); p.add_argument('--assembler', required=True); a = p.parse_args()
    root = Path(__file__).resolve().parents[1]; build = root / 'build'
    manifest = json.loads((root / 'assets/rt-spot-projection/manifest.json').read_text())
    data = base64.b64decode((root / 'assets/rt-spot-projection/rt_spot_projection.dxil.b64').read_text())
    assert hashlib.sha256(data).hexdigest() == manifest['sha256']
    src = build / 'mixed-projection-original.dxil'; src.write_bytes(data)
    source = subprocess.check_output([a.dxc, '-dumpbin', str(src)], text=True)
    full_data = base64.b64decode((root / 'assets/rt-spot/rt_spot_full.dxil.b64').read_text())
    full = build / 'mixed-emitter-original.dxil'; full.write_bytes(full_data)
    full_source = subprocess.check_output([a.dxc, '-dumpbin', str(full)], text=True)
    reused, edits = reuse_centered_rays(source)
    assert len(edits) == 3
    patched = mix(reused, full_source)
    ir = build / 'rt-spot-mixed.ll'; ir.write_text(patched)
    output = build / 'rt_spot_mixed.dxil'
    subprocess.run([a.assembler, str(ir), str(output), str(Path(a.dxc).parent / 'dxcompiler.dll')], check=True)
    result = output.read_bytes(); assert result[:4] == b'DXBC' and any(result[4:20])
    check = subprocess.check_output([a.dxc, '-dumpbin', str(output)], text=True)
    assert sum(l.startswith(TRACE) for l in check.splitlines()) == 3
    (build / 'rt_spot_mixed.h').write_text('#pragma once\ninline constexpr bool kSpotMixedBuilt=true;\nstatic const unsigned char kSpotMixedShader[]={\n' + ','.join(f'0x{x:02x}' for x in result) + '\n};\n')
    report = dict(source_sha256=manifest['sha256'], sha256=hashlib.sha256(result).hexdigest(), emitter_traces=1, projection_traces_conditional=1, point_traces=1, shader_validated=True, rule='emitter_first_projection_when_blocker_in_light_half_or_beyond_apex')
    (build / 'rt-spot-mixed-validation.json').write_text(json.dumps(report, indent=2) + '\n'); print(json.dumps(report))


if __name__ == '__main__':
    main()

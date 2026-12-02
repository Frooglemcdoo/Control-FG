"""R527: per-light spotlight ray choice (SPOT: MIX).

Starts from the hash-locked projection shader with its accepted centered-ray
reuse (one spot trace). Per light, the distance between the projection cone
apex and the emitter decides the ray: a light whose apex sits far from its
emitter (window / hidden lights, e.g. the Panopticon blinds) traces the
original projection ray; every other light traces toward its emitter.
One trace per pixel, and the choice is constant across a light, so there
are no per-pixel seams. Four apex-distance thresholds are built so the
right one can be picked in game. (R525/R526 mixed the two rays per pixel,
which cannot work where the emitter is not where the visible light enters.)
"""
import argparse, base64, hashlib, json, re, subprocess
from pathlib import Path
from rt_spot_centered_reuse import reuse_centered_rays, TRACE
from rt_spot_endpoint import llvm_float
FLOAT_MAX = llvm_float(3.4028234663852886e38)
NEG_FLOAT_MAX = llvm_float(-3.4028234663852886e38)

# Apex-to-emitter distance thresholds (world units, metres in Northlight) and their squares.
VARIANTS = ((0.25, '6.250000e-02'), (1.0, '1.000000e+00'), (4.0, '1.600000e+01'), (16.0, '2.560000e+02'))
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


def mix(source, full_source, threshold2):
    centers = emitter_center_names(full_source)
    for axis in 'xyz':
        assert f'  %Projection{axis} = ' in source, 'projection apex missing'
        assert f'  %ClipNormal{axis} = ' in source, 'authored clip normal missing'
    assert '  %ClipStart = ' in source and '  %ClipReceiverValid = ' in source, 'authored clip plane missing'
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
        '  %SpotMixEmitOriginalMax = fmul fast float %SpotMixEmitLength, 0x3FEFFFFE00000000',
    ]
    # Same authored near-plane clip as the EMITTER raygen (rt_spot_authored_clip):
    # the ray stops at the light's near plane instead of hitting its housing.
    emit += [f'  %SpotMixEmitAxis{axis} = fmul float %SpotMixEmit{axis}, %ClipNormal{axis}' for axis in 'xyz']
    emit += [
        '  %SpotMixEmitAxisXY = fadd float %SpotMixEmitAxisx, %SpotMixEmitAxisy',
        '  %SpotMixEmitAxisDelta = fadd float %SpotMixEmitAxisXY, %SpotMixEmitAxisz',
        '  %SpotMixEmitPlaneEnd = fadd float %ClipStart, %SpotMixEmitAxisDelta',
        '  %SpotMixEmitEndNegative = fcmp olt float %SpotMixEmitPlaneEnd, 0.000000e+00',
        f'  %SpotMixEmitEndFinite = fcmp ogt float %SpotMixEmitPlaneEnd, {NEG_FLOAT_MAX}',
        '  %SpotMixEmitEndValid = and i1 %SpotMixEmitEndNegative, %SpotMixEmitEndFinite',
        '  %SpotMixEmitCrossing = and i1 %ClipReceiverValid, %SpotMixEmitEndValid',
        '  %SpotMixEmitDenominator = fsub float %ClipStart, %SpotMixEmitPlaneEnd',
        f'  %SpotMixEmitDenominatorFinite = fcmp olt float %SpotMixEmitDenominator, {FLOAT_MAX}',
        '  %SpotMixEmitClipValid = and i1 %SpotMixEmitCrossing, %SpotMixEmitDenominatorFinite',
        '  %SpotMixEmitSafeDenominator = select i1 %SpotMixEmitClipValid, float %SpotMixEmitDenominator, float 1.000000e+00',
        '  %SpotMixEmitFraction = fdiv float %ClipStart, %SpotMixEmitSafeDenominator',
        '  %SpotMixEmitClipped = fmul float %SpotMixEmitOriginalMax, %SpotMixEmitFraction',
        '  %SpotMixEmitMax = select i1 %SpotMixEmitClipValid, float %SpotMixEmitClipped, float %SpotMixEmitOriginalMax',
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
    apex = []
    for axis, center in zip('xyz', centers):
        apex += [f'  %SpotMixApex{axis} = fsub fast float %Projection{axis}, {center}',
                 f'  %SpotMixApex{axis}Squared = fmul fast float %SpotMixApex{axis}, %SpotMixApex{axis}']
    apex += ['  %SpotMixApexXY = fadd fast float %SpotMixApexxSquared, %SpotMixApexySquared',
             '  %SpotMixApexDistance2 = fadd fast float %SpotMixApexXY, %SpotMixApexzSquared',
             f'  %SpotMixApexFar = fcmp fast ogt float %SpotMixApexDistance2, {threshold2}']
    replacement = handle + '\n'.join(emit + apex) + '\n' + \
        '  br i1 %SpotMixApexFar, label %SpotMixProjection, label %SpotMixEmitter\n\n' + \
        'SpotMixEmitter:\n  store float %SpotMixEmitMax, float* %249, align 8\n' + emit_ray + '  br label %SpotMixJoin\n\n' + \
        'SpotMixProjection:\n' + store + ray + '  br label %SpotMixJoin\n\n' + \
        'SpotMixJoin:\n' + load + \
        '  %SpotMixFinalMax = select i1 %SpotMixApexFar, float %SpotSegment0Max, float %SpotMixEmitMax\n'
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
    header = ['#pragma once', 'inline constexpr bool kSpotMixedBuilt=true;']
    variants = []
    for index, (metres, squared) in enumerate(VARIANTS):
        patched = mix(reused, full_source, squared)
        ir = build / f'rt-spot-mixed-{index}.ll'; ir.write_text(patched)
        output = build / f'rt_spot_mixed_{index}.dxil'
        subprocess.run([a.assembler, str(ir), str(output), str(Path(a.dxc).parent / 'dxcompiler.dll')], check=True)
        result = output.read_bytes(); assert result[:4] == b'DXBC' and any(result[4:20])
        check = subprocess.check_output([a.dxc, '-dumpbin', str(output)], text=True)
        assert sum(l.startswith(TRACE) for l in check.splitlines()) == 3
        header.append(f'static const unsigned char kSpotMixedShader{index}[]={{\n' + ','.join(f'0x{x:02x}' for x in result) + '\n};')
        variants.append(dict(apex_distance_m=metres, sha256=hashlib.sha256(result).hexdigest()))
    (build / 'rt_spot_mixed.h').write_text('\n'.join(header) + '\n')
    report = dict(source_sha256=manifest['sha256'], variants=variants, traces_per_pixel=1, shader_validated=True, rule='per_light_projection_when_apex_far_from_emitter')
    (build / 'rt-spot-mixed-validation.json').write_text(json.dumps(report, indent=2) + '\n'); print(json.dumps(report))


if __name__ == '__main__':
    main()

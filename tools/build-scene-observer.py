#!/usr/bin/env python3
"""Build the bounded PE32 display queue observer without a CRT."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def build(selftest=False):
    spec = importlib.util.spec_from_file_location('shadow_build', ROOT/'tools/build-shadow-bridge.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    output = ROOT/('working/build/scene-observer-selftest' if selftest else 'working/build/scene-observer')
    output.mkdir(parents=True, exist_ok=True)
    definition = output/'kernel32.def'
    imports={**module.IMPORTS,'FindFirstChangeNotificationA':12,'FindNextChangeNotification':4,'FindCloseChangeNotification':4,'WaitForSingleObject':8,'GetFileAttributesA':4,'CreateFileMappingA':24,'MapViewOfFile':20,'GetFileSize':8,'UnmapViewOfFile':4,'ReadFile':20,'Sleep':4,'GetTickCount':0,'AddVectoredExceptionHandler':8,'HeapCreate':12,'GetProcAddress':8,'GetCurrentThreadId':0,'GetCurrentThread':0,'GetThreadTimes':20,'QueryPerformanceCounter':4,'QueryPerformanceFrequency':4,'InitializeCriticalSection':4,'EnterCriticalSection':4,'LeaveCriticalSection':4}
    definition.write_text('LIBRARY KERNEL32.dll\nEXPORTS\n'+''.join(f'{n}@{s}\n' for n,s in imports.items()))
    subprocess.run(['llvm-dlltool','-m','i386','-D','KERNEL32.dll','-d',str(definition),'-l',str(output/'kernel32.lib'),'--kill-at'],check=True)
    flags = ['clang','--target=i686-pc-windows-msvc','-O2','-ffreestanding','-fno-builtin',
             '-fno-stack-protector','-mno-sse','-mno-mmx','-Wall','-Wextra','-Werror']
    if selftest:
        flags += ['-DMNM_SCENE_SELFTEST']
    names=('observer.c','entry.S','world_trace.c','world_entry.S','world_stream.c','world_lifetime.c','canvas_startup.c','canvas_startup.S','startup_queue.c','kind8_observer.c','canvas_producers.c','canvas_producers.S','palette_observation.S','font_observation.S','drawing_publication.S','glyph_live.c','control_limit.c','control_limit_entry.S','glyph_leave.S','glyph_route.c','font_lifetime.c','font_lifetime.S','required_boundaries.c','required_boundaries.S')
    for name in names:
        subprocess.run([*flags,'-c',str(ROOT/'runtime/scene'/name),'-o',str(output/(name+'.obj'))],check=True)
    backend_names=('glyph_backend.c','glyph_backend_state.c','glyph_backend_x87.S','word_backend_state.c')
    for name in backend_names:
        subprocess.run([*flags,'-c',str(ROOT/'reconstruction/rendering'/name),'-o',str(output/(name+'.obj'))],check=True)
    dll = output/'MnmScene.dll'
    exports = ['/export:SceneCursorHookV1=_SceneCursorHookV1@16','/export:SceneCopyCallerV1=_SceneCopyCallerV1@16','/export:SceneDrawingUpdatePrepareV1=_SceneDrawingUpdatePrepareV1@16','/export:SceneDrawingUpdateCommitV1=_SceneDrawingUpdateCommitV1@20','/export:SceneDrawingUpdateCancelV1=_SceneDrawingUpdateCancelV1@4','/export:SceneDrawingPrimitivePointV1=_SceneDrawingPrimitivePointV1@8','/export:SceneDrawingSourceAdmissionV1=_SceneDrawingSourceAdmissionV1@8','/export:SceneDrawingClientStoragePointV2=_SceneDrawingClientStoragePointV2@16','/export:SceneDrawingStoragePointV2=_SceneDrawingStoragePointV2@20','/export:SceneDrawingClientStoragePointV1=_SceneDrawingClientStoragePointV1@16','/export:SceneDrawingStoragePointV1=_SceneDrawingStoragePointV1@20','/export:SceneDrawingUpdateBoundaryV1=_SceneDrawingUpdateBoundaryV1@16','/export:SceneDrawingSourceLeaseV1=_SceneDrawingSourceLeaseV1@16','/export:SceneDrawingSourceBytesV1=_SceneDrawingSourceBytesV1@20','/export:SceneDrawingActionV1=_SceneDrawingActionV1@28','/export:ScenePacerObservationV1=_ScenePacerObservationV1@8','/export:SceneDrawingSourcePointV1=_SceneDrawingSourcePointV1@12','/export:SceneDrawingSourcePairV1=_SceneDrawingSourcePairV1@16']
    exports += ['/export:SceneNextWorldFrameV1=_SceneNextWorldFrameV1@12',
                '/export:SceneWorldFrameObservationV1=_SceneWorldFrameObservationV1@12',
                '/export:SceneDisplayFadeV1=_SceneDisplayFadeV1@12',
                '/export:SceneDisplayFadeCompareV1=_SceneDisplayFadeCompareV1@0',
                '/export:SceneHudCopyV1=_SceneHudCopyV1@8',
                '/export:ScenePostQueueBypassCountV1=_ScenePostQueueBypassCountV1@0']
    if selftest:
        exports += ['/export:SceneInstallForTest=_SceneInstallForTest@4','/export:GlyphAdmissionForTest=_GlyphAdmissionForTest@0','/export:GlyphProductionForTest=_GlyphProductionForTest@0']
    subprocess.run(['lld-link',*exports,'/dll','/machine:x86','/entry:DllMain@12','/nodefaultlib','/safeseh:no',
                    '/timestamp:0',f'/out:{dll}',*[str(output/(name+'.obj')) for name in (*names,*backend_names)],str(output/'kernel32.lib')],check=True)
    paths = [*sorted((ROOT/'runtime/scene').glob('*.[chS]')),ROOT/'reconstruction/rendering/kind8_class.h',ROOT/'reconstruction/rendering/kind8_sprite_class.h',ROOT/'protocols/include/mnm/world_effect_raster_v1.h',ROOT/'reconstruction/rendering/generic_producer_caller.h',ROOT/'runtime/shadow/win32_min.h',ROOT/'protocols/include/mnm/drawing_primitive_point_v1.h',ROOT/'protocols/include/mnm/canvas_producers_v4.h',ROOT/'protocols/include/mnm/canvas_producers_v5.h',ROOT/'protocols/include/mnm/engine_cadence_queue_point_v1.h',ROOT/'protocols/include/mnm/drawing_source_point_v1.h',ROOT/'protocols/include/mnm/drawing_storage_point_v1.h',ROOT/'protocols/include/mnm/drawing_storage_point_v2.h',ROOT/'reconstruction/rendering/vertical_bar.h',
             ROOT/'protocols/include/mnm/scene_actor_observation_v1.h',ROOT/'protocols/include/mnm/scene_actor_observation_v2.h',ROOT/'protocols/include/mnm/scene_snapshot_v1.h',ROOT/'protocols/include/mnm/world_frame_v1.h',ROOT/'protocols/include/mnm/world_channel_v1.h',ROOT/'protocols/include/mnm/world_channel_v2.h',ROOT/'protocols/include/mnm/canvas_producers_v1.h',ROOT/'protocols/include/mnm/canvas_producers_v2.h',ROOT/'protocols/include/mnm/canvas_producers_v3.h',ROOT/'protocols/include/mnm/world_continuous_v3.h',ROOT/'protocols/include/mnm/world_continuous_v4.h',ROOT/'protocols/include/mnm/world_continuous_v5.h',ROOT/'protocols/include/mnm/world_continuous_v6.h',ROOT/'protocols/include/mnm/world_continuous_v7.h',ROOT/'protocols/include/mnm/world_continuous_checksum.h',ROOT/'protocols/include/mnm/world_raster_descriptor_crc.h',ROOT/'protocols/include/mnm/world_descriptor_capability_v1.h',ROOT/'protocols/include/mnm/world_reply_wake_v1.h',ROOT/'protocols/include/mnm/world_raster_batch_v3.h',ROOT/'runtime/render/pacer_yield.h',ROOT/'runtime/render/precise_clock.h',Path(__file__).resolve(),ROOT/'tools/build-shadow-bridge.py',*[ROOT/'reconstruction/rendering'/n for n in (*backend_names,'glyph_backend.h','glyph_backend_state.h','word_backend_state.h')]]
    paths += [ROOT/'protocols/include/mnm/drawing_caller_state_v1.h',ROOT/'protocols/include/mnm/drawing_caller_state_v2.h',ROOT/'runtime/canvas-writers/raster_workspace.h',ROOT/'reconstruction/rendering/raster_pixels.h',ROOT/'reconstruction/rendering/pixel_kernel.h']
    paths += [ROOT/'protocols/include/mnm/drawing_caller_bindings_v1.h', ROOT/'protocols/include/mnm/control_limit_v2.h']
    paths += [ROOT/'protocols/include/mnm/hud_composition_v3.h']
    paths += [ROOT/'protocols/include/mnm/hud_composition_v4.h']
    paths += [ROOT/'protocols/include/mnm/hud_composition_v5.h']
    paths += [ROOT/'protocols/include/mnm'/f'hud_composition_v{version}.h' for version in (6, 7, 8, 9, 10, 11)]
    paths += [ROOT/'reconstruction/rendering/world_generic_runs.h',
              ROOT/'protocols/include/mnm/world_terrain_sources_v2.h',
              ROOT/'protocols/include/mnm/world_terrain_draws_v1.h',
              ROOT/'protocols/include/mnm/live_scene_world_v1.h']
    paths += [ROOT/'protocols/include/mnm/drawing_caller_state_v3.h']
    paths += [ROOT/'protocols/include/mnm/drawing_caller_state_v4.h']
    paths += [ROOT/'protocols/include/mnm/drawing_caller_state_v5.h']
    paths += [ROOT/'protocols/include/mnm/drawing_caller_tail_v1.h', ROOT/'protocols/include/mnm/required_boundaries_v1.h']
    (output/'manifest.json').write_text(json.dumps({'architecture':'PE32 i386','sha256':hashlib.sha256(dll.read_bytes()).hexdigest(),
        'sources':{str(p.relative_to(ROOT)):hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}},indent=2)+'\n')
    if selftest:
        definition = output/'scene.def'
        definition.write_text('LIBRARY MnmScene.dll\nEXPORTS\nSceneInstallForTest@4\n')
        subprocess.run(['llvm-dlltool','-m','i386','-D','MnmScene.dll','-d',str(definition),'-l',str(output/'scene.lib'),'--kill-at'],check=True)
        subprocess.run([*flags,'-c',str(ROOT/'runtime/scene/selftest.c'),'-o',str(output/'selftest.obj')],check=True)
        subprocess.run(['lld-link','/machine:x86','/entry:start','/subsystem:console','/base:0x18000000','/nodefaultlib','/safeseh:no',
                        '/timestamp:0',f'/out:{output / "selftest.exe"}',str(output/'selftest.obj'),str(output/'scene.lib'),str(output/'kernel32.lib')],check=True)
        subprocess.run([*flags,'-c',str(ROOT/'runtime/scene/world_stream_selftest.c'),'-o',str(output/'world_stream_selftest.obj')],check=True)
        subprocess.run(['lld-link','/machine:x86','/entry:start','/subsystem:console','/nodefaultlib','/safeseh:no',
                        '/timestamp:0',f'/out:{output / "world-stream-selftest.exe"}',str(output/'world_stream_selftest.obj'),
                        str(output/'world_stream.c.obj'),str(output/'kernel32.lib')],check=True)
    return dll


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--selftest',action='store_true')
    print(build(parser.parse_args().selftest))

"""Exercise date-folder batches through the real launcher, AS4 and detector."""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser()
    for key in ['exe', 'source-ser', 'as4', 'transit', 'work']:
        parser.add_argument('--' + key, required=True)
    args = parser.parse_args()
    work = Path(args.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    root = work/'capture'
    sources = [root/'Sun_Ha/2026-10-15/Ha/capture.ser',
               root/'Sun_Ha/2026-10-15/Ca/capture.ser',
               root/'Sun_Ha/20261016/capture.ser',
               root/'Jupiter/2026-10-16/jupiter.ser']
    for source in sources:
        source.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(args.source_ser, source)
    hashes = {str(f): digest(f) for f in sources}
    env = os.environ.copy()
    env['QT_QPA_PLATFORM'] = 'offscreen'

    def invoke(arguments, expected=0):
        result = subprocess.run([args.exe, *arguments], env=env, capture_output=True, timeout=240)
        assert result.returncode == expected, (result.returncode, result.stderr.decode(errors='replace'))

    def load(path):
        return json.loads(Path(path).read_text(encoding='utf-8-sig'))

    def save(path, value):
        Path(path).parent.mkdir(parents=True, exist_ok=True)
        Path(path).write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf8')

    def record(stage, name, original):
        out = work/(name+'-profile.json')
        invoke(['--record-profile', stage, name, str(original), str(work/'processing-profiles'),
                '--output', str(out)])
        return load(out)['profile']

    template = (Path(__file__).parent.parent/'quickstart/as4_defaults.as3').read_text(encoding='utf8')
    profiles = []
    for ratio in [17, 33]:
        text = re.sub(r'(?m)^([ \t]*_stack_frames_percentage_1[ \t]+)[^\r\n]*',
                      lambda m: m[1]+str(ratio), template)
        preset = work/f'original-{ratio}.as3'
        preset.write_bytes(text.replace('\n', '\r\n').encode('ascii'))
        profiles.append(record('stack', f'AS4-{ratio}percent', preset))
        transit = work/f'original-transit-{ratio}.json'
        save(transit, {'input': 'ignored-original-folder', 'output_subfolder': 'SE',
                       'config': {'max_dimension': 192 if ratio == 17 else 256,
                                  'min_area': ratio, 'export_format': 'FITS'}})
        profiles.append(record('transit', f'Transit-area-{ratio}', transit))
    # Source settings may change later: managed snapshots must retain their original values.
    (work/'original-17.as3').write_text('changed external file', encoding='ascii')
    save(work/'original-transit-17.json', {'config': {'min_area': 9999}})
    assert digest(profiles[0]['path']) == profiles[0]['sha256']
    assert load(profiles[1]['path'])['config']['min_area'] == 17
    invoke(['--scan', str(root), '--output', str(work/'initial-scan.json')])
    initial = load(work/'initial-scan.json')
    assert initial['sources'] == 4 and len(initial['jobs']) == 5
    assignments = {}
    for job in initial['jobs']:
        if job['target'] != 'Sun_Ha':
            continue
        offset = 0 if Path(job['source']).name == '2026-10-15' else 2
        assignments[job['id']] = profiles[offset + (job['stage'] == 'transit')]['id']
    save(root/'.quickstart/date-parameters.json', assignments)
    software = [{'key': 'planetcapture', 'name': 'PlanetCapture', 'path': ''},
                {'key': 'as4', 'name': 'AS4', 'path': args.as4},
                {'key': 'transit', 'name': 'Transit', 'path': args.transit}]
    config = {'captureRoot': str(root), 'targetFilter': 'Sun_Ha', 'timeoutMinutes': 2,
              'software': software, 'processingProfiles': profiles}
    config_path = work/'settings.json'
    save(config_path, config)
    # Restore a real pending queue to operate the parameter dialogs before execution.
    save(root/'.quickstart/queue.json', {'jobs': [dict(j, profileId=assignments.get(j['id'], ''), enabled=True)
                                               for j in initial['jobs']]})
    for stage, profile, label in [('stack', profiles[0], 'UI-recorded-AS4'),
                                   ('transit', profiles[1], 'UI-recorded-transit')]:
        output = work/(label+'.json')
        invoke(['--config', str(config_path), '--profile-dialog-smoke', stage, profile['path'], label, str(output)])
        assert load(output)['ok'] and digest(load(output)['profile']['path']) == profile['sha256']
    invoke(['--config', str(config_path), '--date-parameters-smoke', str(work/'date-dialog.json')])
    date_dialog = load(work/'date-dialog.json')
    assert date_dialog['ok'] and date_dialog['initialSelectionValid'] and len(date_dialog['jobs']) == 2
    # Set the intended per-date presets again after verifying dialog changes persist.
    save(root/'.quickstart/date-parameters.json', assignments)
    invoke(['--config', str(config_path), '--workflow-smoke', str(work/'workflow.json')])
    result = load(work/'workflow.json')
    assert result['ok'] and len(result['jobs']) == 5
    visible = [j for j in result['jobs'] if j['visible']]
    assert len(visible) == 4 and all(j['state'] == 'completed' for j in visible)
    assert all(j['state'] == 'pending' for j in result['jobs'] if not j['visible']), 'filtered Jupiter must not run'
    manifests = list((root/'.quickstart/work').glob('*/batch.json'))
    assert len(manifests) == 4, 'one native invocation per date and stage, not per SER'
    for job in visible:
        ratio = 17 if Path(job['source']).name == '2026-10-15' else 33
        count = 2 if ratio == 17 else 1
        assert len(job['inputs']) == count
        assert job['profileId'] == assignments[job['id']]
        folder = Path(job['result'])
        manifest_path = next(p for p in manifests if load(p)['job']['id'] == job['id'])
        manifest = load(manifest_path)
        assert len(manifest['inputs']) == count
        preset = next(p for p in profiles if p['id'] == job['profileId'])
        assert manifest['parameterSha256'] == preset['sha256']
        if job['stage'] == 'stack':
            images = list(folder.rglob('*.tif'))
            assert len(images) == count and all(f.parent.name == f'AS_P{ratio}' for f in images), 'date-specific AS4 ratio must take effect'
            session = (manifest_path.parent/'session.as3').read_text(encoding='ascii')
            assert len(re.findall(r'(?m)^  file +', session)) == count
        else:
            summaries = list(folder.rglob('batch_summary.csv'))
            assert len(summaries) == 1
            with summaries[0].open(encoding='utf-8-sig', newline='') as stream:
                rows = list(csv.DictReader(stream))
            assert len(rows) == count and all(row['events'] == '0' and row['status'] in ['skipped', '跳过'] for row in rows)
            assert load(manifest_path.parent/'parameters.json')['config']['min_area'] == ratio
            assert '--config' in manifest['arguments']
        assert not list((manifest_path.parent/'input').glob('*.ser')), 'temporary links cleaned after completion'
    assert hashes == {str(f): digest(f) for f in sources}
    invoke(['--scan', str(root), '--output', str(work/'rescan.json')])
    scan = load(work/'rescan.json')
    assert scan['stacked'] == 3 and scan['transitDone'] == 3 and len(scan['jobs']) == 1
    assert scan['jobs'][0]['target'] == 'Jupiter'
    # Failure stops the rest of the queue; reopening with corrected exe resumes both stages.
    failure_root = work/'failure-capture'
    fixture = failure_root/'Sun_Ha/2026-10-16/retry.ser'
    fixture.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(args.source_ser, fixture)
    config['captureRoot'] = str(failure_root)
    config['solarPreset'] = profiles[0]['path']
    config['software'][1]['path'] = str(work/'missing-AS4.exe')
    fail_config = work/'failure-settings.json'
    save(fail_config, config)
    invoke(['--config', str(fail_config), '--workflow-smoke', str(work/'failure.json')], expected=1)
    failed = load(work/'failure.json')
    assert not failed['ok'] and [j['state'] for j in failed['jobs']] == ['failed', 'pending']
    assert not (failure_root/'.quickstart/state.json').exists()
    config['software'][1]['path'] = args.as4
    save(fail_config, config)
    invoke(['--config', str(fail_config), '--workflow-smoke', str(work/'retry.json')])
    assert load(work/'retry.json')['ok']
    evidence = {'passed': ['named profile import through shared recording API',
                           'AS4 and transit profile recording dialogs save real snapshots',
                           'date dialog restores, changes and persists both selected presets',
                           'immutable snapshots survive changes to external parameter files',
                           'date grouping includes filter subfolders and duplicate basenames',
                           'celestial target filter excludes other targets from execution',
                           'four native batches for six date-stage file inputs',
                           'AS4 per-date 17% and 33% settings produce matching output folders',
                           'different native transit configs frozen and supplied per date',
                           'all sources in each batch have verified results',
                           'no-event native batch acknowledges every SER',
                           'temporary hardlinks cleaned', 'source SHA256 unchanged',
                           'rescan excludes completed stages and retains filtered target',
                           'failure pauses remaining queue', 'failure creates no completion record',
                           'saved date queue retry succeeds']}
    save(work/'processing-results.json', evidence)
    print(f"{len(evidence['passed'])} date-batch integration checks passed")


if __name__ == '__main__':
    main()

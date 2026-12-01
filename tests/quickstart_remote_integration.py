"""Software-only integration. Never connects physical devices."""
import argparse
import http.client
import json
import os
from pathlib import Path
import socket
import subprocess
import time


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', required=True)
    parser.add_argument('--work', required=True)
    parser.add_argument('--simulate-devices', action='store_true')
    args = parser.parse_args()
    work = Path(args.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    if args.simulate_devices:
        profile = {'schema': 1, 'mainCamera': {'remembered': False}, 'additionalCameras': [],
                   'peripherals': [{'operationType': kind, 'instance': 1, 'kind': 'simulator',
                                    'progId': 'PlanetCapture.Simulator.'+kind}
                                   for kind in ['FilterWheel', 'Focuser', 'Telescope', 'Switch']]}
        data = json.dumps({'AutomationSimulatorSuite': profile}, separators=(',', ':'))
        settings = work/'settings/PlanetCapture/PlanetCapture.ini'
        settings.parent.mkdir(parents=True, exist_ok=True)
        settings.write_text('[devices]\nactiveConnectionProfile=AutomationSimulatorSuite\n'
                            'connectionProfilesJson="@ByteArray('+data.replace('"', '\\"')+')"\n',
                            encoding='utf8')
    with socket.socket() as probe:
        probe.bind(('127.0.0.1', 0))
        port = probe.getsockname()[1]
    token = 'quickstart-isolated-software-test'
    env = os.environ.copy()
    env.update(QT_QPA_PLATFORM='offscreen', PLANETCAPTURE_SOFTWARE_ONLY='1',
               PLANETCAPTURE_AUTOMATION_TOKEN=token,
               PLANETCAPTURE_TEST_SETTINGS_DIRECTORY=str(work/'settings'))
    log = (work/'planetcapture-output.log').open('wb')
    process = subprocess.Popen([args.exe, '--automation-port', str(port), '--demo'],
                               env=env, stdout=log, stderr=log)
    checks = []

    def request(route, data=None, authenticate=True):
        conn = http.client.HTTPConnection('127.0.0.1', port, timeout=10)
        headers = {'Content-Type': 'application/json'}
        if authenticate:
            headers['X-PlanetCapture-Token'] = token
        conn.request('POST' if data is not None else 'GET', '/api/v1/automation/'+route,
                     json.dumps(data).encode() if data is not None else None, headers)
        response = conn.getresponse()
        result = response.status, json.loads(response.read())
        conn.close()
        return result

    def check(condition, label):
        assert condition, label
        checks.append(label)

    def wait_job(job_id):
        for _ in range(60):
            _, body = request('job')
            job = body['job']
            assert job['id'] == job_id
            if job['phase'] != 'running':
                return job
            time.sleep(.1)
        raise AssertionError('job timeout')

    try:
        for _ in range(80):
            try:
                status, catalog = request('catalog')
                if status == 200:
                    break
            except (ConnectionError, OSError):
                pass
            if process.poll() is not None:
                raise RuntimeError(f'PlanetCapture exited {process.returncode}')
            time.sleep(.5)
        else:
            raise RuntimeError('API did not start')
        check(catalog['version'] == 1 and bool(catalog['profiles']), 'catalog and named equipment presets')
        check(len(catalog['actions']) > 30, 'device action catalog exported')
        check(not next(a for a in catalog['actions'] if a['id'] == 'sun/center')['available'], 'solar centering explicitly unavailable')
        check(request('catalog', authenticate=False)[0] == 403, 'missing token refused')
        status, response = request('run', {'action': 'sun/slew'})
        check(status == 409 and not response['ok'], 'solar slew requires explicit safety field')
        status, response = request('run', {'action': 'sun/center'})
        check(status == 409 and not response['ok'], 'unimplemented solar center refused')
        status, response = request('run', {'action': 'does-not-exist'})
        check(status == 409, 'unknown action refused')
        status, response = request('run', {'action': 'profile/connect', 'parameters': {'profile': 'missing-preset'}})
        check(status == 409, 'missing preset cannot silently fall back')
        status, response = request('run', {'action': 'wait', 'parameters': {'seconds': 1}})
        check(status == 200, 'wait accepted')
        check(request('run', {'action': 'wait', 'parameters': {'seconds': 0}})[0] == 409, 'overlapping actions refused')
        check(wait_job(response['job']['id'])['phase'] == 'completed', 'job completes asynchronously')
        # TCP fragmentation must not execute a partial JSON body.
        payload = json.dumps({'action': 'wait', 'parameters': {'seconds': 0}}).encode()
        headers = (f'POST /api/v1/automation/run HTTP/1.1\r\nHost: localhost\r\n'
                   f'X-PlanetCapture-Token: {token}\r\nContent-Type: application/json\r\n'
                   f'Content-Length: {len(payload)}\r\n\r\n').encode()
        with socket.create_connection(('127.0.0.1', port), timeout=5) as conn:
            conn.sendall(headers+payload[:8]);conn.settimeout(.2)
            try:
                first = conn.recv(4096)
                raise AssertionError(f'premature response {first!r}')
            except socket.timeout:
                pass
            conn.sendall(payload[8:]);conn.settimeout(5)
            response_bytes = b''
            while True:
                chunk = conn.recv(65536)
                if not chunk:
                    break
                response_bytes += chunk
            check(response_bytes.startswith(b'HTTP/1.1 200'), 'fragmented body parsed only when complete')
        _, current = request('job');wait_job(current['job']['id'])
        status, response = request('run', {'action': 'autofocus'})
        if status == 200:
            check(wait_job(response['job']['id'])['phase'] == 'failed', 'missing focuser is a failed action')
        else:
            check(status == 409, 'busy autofocus refused')
        conn = http.client.HTTPConnection('127.0.0.1', port, timeout=5)
        conn.request('GET', '/api/v1/status');response = conn.getresponse()
        check(response.status == 200 and json.loads(response.read())['application'] == 'PlanetCapture', 'legacy status API preserved')
        conn.close()
        status, response = request('run', {'action': 'camera-settings/main/fullFrame'})
        check(status == 200 and response['job']['phase'] == 'completed', 'main camera maximum resolution uses its SDK panel')
        status, response = request('run', {'action': 'camera-settings/main/image', 'parameters': {'cameraRoiWidth': -1}})
        check(status == 200 and response['job']['phase'] == 'failed', 'invalid camera ROI is a failed job')
        if args.simulate_devices:
            status, response = request('run', {'action': 'profile/connect', 'parameters': {'profile': 'AutomationSimulatorSuite'}})
            check(status == 200 and wait_job(response['job']['id'])['phase'] == 'completed', 'named preset connects all four simulator device types')
            time.sleep(1)
            for action, params, label in [
                ('device/Focuser/1/focuserMoveButton', {'focuserTargetSpin': 12345}, 'focuser target movement completes'),
                ('device/FilterWheel/1/filterMoveButton', {'filterTargetCombo': 1}, 'filter wheel change completes'),
                ('device/Telescope/1/mountGuide_2', {'mountPulseDurationSpin': 500, 'mountSlewRateCombo': 0}, 'mount jog waits for its stop'),
                ('device/Switch/1/switchToggle_0', {'value': True}, 'switch channel action completes'),
            ]:
                started = time.monotonic()
                status, response = request('run', {'action': action, 'parameters': params})
                check(status == 200 and wait_job(response['job']['id'])['phase'] == 'completed', label)
                if 'mountGuide' in action:
                    check(time.monotonic()-started >= .5, 'mount timer cannot report early success')
        (work/'remote-results.json').write_text(json.dumps({'passed': checks}, indent=2), encoding='utf-8')
        print(f'{len(checks)} remote integration checks passed')
    finally:
        process.terminate()
        process.wait(timeout=15)
        log.close()


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""Serve character info or bridge T5 chat to a Tuya workflow session."""

import argparse
from contextlib import contextmanager
import hmac
import json
import os
from pathlib import Path
import selectors
import socket
import subprocess
import sys
import tempfile
import threading
import time

from host.character_store import (
    CHARACTER_DIR,
    find_character_json,
    is_valid_character_id,
    validate_character_json,
)

ROOT = Path(__file__).resolve().parents[1]
DEMO = ROOT / 'host/workflow_client/build/workflow_variables_demo'
DEFAULT_PORT = 8081
CREDENTIAL_FIELDS = {
    'TUYA_DEVICE_ID': 'devid',
    'TUYA_SECRET_KEY': 'secret_key',
    'TUYA_LOCAL_KEY': 'local_key',
}
MAX_REQUEST = 4096
MAX_RESPONSE = 8192
MAX_WORKFLOW_REQUEST = 16384
MAX_CHAT_PARAMS = 15000
MAX_HISTORY_BYTES = 6000
MAX_HISTORY_TURNS = 10
MAX_VOICE_REQUEST = 65536  # JSON escaping can expand both transcripts.
MAX_VOICE_TEXT = 8192
MAX_VOICE_CONTEXT = 16384
MAX_VOICE_CONTEXT_CARD = MAX_VOICE_CONTEXT + MAX_RESPONSE
MAX_CONNECTIONS = 16
HANDSHAKE_TIMEOUT = 4
CHAT_IDLE_TIMEOUT = 200
WORKFLOW_TIMEOUT = 190
HISTORY_LOCKS = [threading.Lock() for _ in range(MAX_CONNECTIONS)]


class DeadlineLines:
    """Preserve any bytes after the first LF and bound the whole frame read."""

    def __init__(self, receive):
        self.receive = receive
        self.pending = bytearray()

    def read(self, limit, timeout, *, idle_timeout=None):
        deadline = time.monotonic() + (idle_timeout if not self.pending and idle_timeout else timeout)
        while True:
            end = self.pending.find(b'\n')
            if 0 <= end < limit:
                line = bytes(self.pending[:end + 1])
                del self.pending[:end + 1]
                return line
            if len(self.pending) >= limit:
                raise ValueError('oversized message')
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError('message deadline expired')
            chunk = self.receive(min(4096, limit - len(self.pending)), remaining)
            if not chunk:
                if self.pending:
                    raise ValueError('truncated message')
                raise EOFError('connection closed')
            if not self.pending and idle_timeout:
                deadline = time.monotonic() + timeout
            self.pending.extend(chunk)


def history_lock(character_id):
    return HISTORY_LOCKS[hash(character_id) % len(HISTORY_LOCKS)]


def read_line(stream, limit):
    line = stream.readline(limit + 1)
    if not line:
        raise EOFError('connection closed')
    if len(line) > limit or not line.endswith(b'\n'):
        raise ValueError('invalid or oversized message')
    return line


def compact_json(payload):
    return json.dumps(payload, ensure_ascii=False, separators=(',', ':'))


def encode_line(payload):
    return compact_json(payload).encode('utf-8') + b'\n'


def send(stream, payload, limit=MAX_RESPONSE):
    data = encode_line(payload)
    if len(data) > limit:
        raise ValueError('message too large')
    if isinstance(stream, socket.socket):
        stream.settimeout(HANDSHAKE_TIMEOUT)
        stream.sendall(data)
        return
    view = memoryview(data)
    while view:
        written = stream.write(view)
        if not written:
            raise OSError('connection closed')
        view = view[written:]
    stream.flush()


def send_workflow(stream, payload, deadline):
    data = encode_line(payload)
    if len(data) > MAX_WORKFLOW_REQUEST:
        raise ValueError('workflow message too large')
    fd = stream.fileno()
    pending = memoryview(data)
    with selectors.DefaultSelector() as selector:
        selector.register(fd, selectors.EVENT_WRITE)
        while pending:
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not selector.select(remaining):
                raise TimeoutError('workflow input timed out')
            try:
                written = os.write(fd, pending)
            except BlockingIOError:
                continue
            if not written:
                raise OSError('workflow input closed')
            pending = pending[written:]


def load_character(character_id):
    if not is_valid_character_id(character_id):
        raise ValueError("invalid character ID")
    data = find_character_json(CHARACTER_DIR, character_id).read_bytes().decode("utf-8")
    return data, validate_character_json(data)


def card_text(value, limit, default=''):
    if not isinstance(value, str) or not value.strip() or '\0' in value:
        return default
    return value.encode('utf-8', errors='replace')[:limit].decode('utf-8', errors='ignore')


def load_history(path):
    try:
        records = json.loads(path.read_text(encoding='utf-8'))
    except FileNotFoundError:
        return []
    if not isinstance(records, list) or len(records) % 2:
        raise ValueError('invalid history')
    for index, record in enumerate(records):
        role = 'user' if index % 2 == 0 else 'assistant'
        fields = {'role', 'content'} if role == 'user' else {'role', 'content', 'turn_id'}
        if (not isinstance(record, dict) or record.get('role') != role or record.keys() - fields or
                ('turn_id' in record and not valid_turn_id(record['turn_id']))):
            raise ValueError('invalid history role')
        content = record.get('content')
        if not isinstance(content, str) or not content or '\0' in content:
            raise ValueError('invalid history content')
        content.encode('utf-8')
    return records


def save_history(path, records):
    path.parent.mkdir(exist_ok=True)
    output = tempfile.NamedTemporaryFile(mode='w', encoding='utf-8', dir=path.parent,
                                         prefix='.history-', delete=False)
    temporary = Path(output.name)
    try:
        with output:
            output.write(compact_json(records) + '\n')
        temporary.replace(path)
    finally:
        temporary.unlink(missing_ok=True)


def chat_param_size(background, history):
    return len(compact_json({
        'CHARACTER_BG': {'value': background},
        'HISTORY': {'value': history},
    }).encode('utf-8'))


def recent_history(records, background):
    """Keep a contiguous suffix of complete turns within both cloud budgets."""
    recent = []
    for offset in range(2, min(len(records), 2 * MAX_HISTORY_TURNS) + 1, 2):
        candidate = [{'role': item['role'], 'content': item['content']}
                     for item in records[-offset:]]
        history = compact_json(candidate)
        if len(history.encode('utf-8')) > MAX_HISTORY_BYTES or chat_param_size(background, history) > MAX_CHAT_PARAMS:
            break
        recent = candidate
    return recent


def valid_turn_id(turn_id):
    return (isinstance(turn_id, str) and len(turn_id) == 23 and
            [len(part) for part in turn_id.split('-')] == [8, 4, 4, 4] and
            all(char in '0123456789abcdef-' for char in turn_id))


def serve_voice(stream, mode, request, background, history_path, character_id, card):
    if mode == 'voice_context':
        if chat_param_size(background, '[]') > MAX_CHAT_PARAMS:
            raise ValueError('character background exceeds the workflow packet budget')
        history = compact_json(recent_history(load_history(history_path), background))
        response = {'ready': True, 'character_bg': background, 'history': history}
        limit = MAX_VOICE_CONTEXT
        if request.get('include_card') is True:
            response.update(card)
            limit = MAX_VOICE_CONTEXT_CARD
        send(stream, response, limit)
        return

    turn_id = request.get('turn_id')
    asr = request.get('asr')
    reply = request.get('reply')
    if (not valid_turn_id(turn_id) or
            not all(isinstance(text, str) and text.strip() and '\0' not in text and
                    len(text.encode('utf-8')) <= MAX_VOICE_TEXT for text in (asr, reply))):
        raise ValueError('invalid voice turn')

    with history_lock(character_id):
        records = load_history(history_path)
        for index in range(1, len(records), 2):
            if records[index].get('turn_id') == turn_id:
                if records[index - 1]['content'] != asr or records[index]['content'] != reply:
                    raise ValueError('voice turn ID is already in use')
                break
        else:
            records.extend([{'role': 'user', 'content': asr},
                            {'role': 'assistant', 'content': reply, 'turn_id': turn_id}])
            save_history(history_path, records)
    send(stream, {'ready': True})


def serve_client(conn, region, workflow_logs=False, *, workflow_env=None):
    def receive(size, timeout):
        conn.settimeout(timeout)
        return conn.recv(size)

    lines = DeadlineLines(receive)
    proc = None
    stage = 'reading character handshake'
    character_id = None
    with conn as stream:
        try:
            initial_line = lines.read(MAX_VOICE_REQUEST, HANDSHAKE_TIMEOUT)
            initial_request = json.loads(initial_line)
            stage = 'checking character ID'
            if not isinstance(initial_request, dict):
                raise ValueError('first request must be a JSON object')
            mode = initial_request.get('mode', 'chat')
            if mode != 'voice_commit' and len(initial_line) > MAX_REQUEST:
                raise ValueError('first request is too long')
            if mode in ('voice_context', 'voice_commit'):
                expected = (workflow_env if workflow_env is not None else os.environ).get('YWYG_VOICE_TOKEN')
                supplied = initial_request.get('token')
                if not expected or not isinstance(supplied, str) or not hmac.compare_digest(
                        expected.encode('utf-8'), supplied.encode('utf-8')):
                    raise ValueError('voice authorization failed')
            if 'character_id' not in initial_request:
                if 'text' in initial_request:
                    raise ValueError('received a text message before the character handshake')
                raise ValueError('first request is missing character_id')
            character_id = initial_request['character_id']
            if not isinstance(character_id, str):
                raise ValueError(f'character_id must be a string, got {type(character_id).__name__}')
            if not is_valid_character_id(character_id):
                raise ValueError(f'character_id must contain 1–32 lowercase ASCII letters, digits or underscores; got {len(character_id)} characters')
            stage = 'loading character settings'
            background, character = load_character(character_id)
            ready = {
                'ready': True,
                'name': card_text(character.get('name'), 128, character_id),
                'first_greeting': card_text(character.get('first_greeting'), 1024),
            }
            if mode in ('voice_context', 'voice_commit'):
                stage = 'handling voice history'
                history_path = CHARACTER_DIR / character_id / 'history.json'
                serve_voice(stream, mode, initial_request, background, history_path, character_id, ready)
                return
            if mode == 'info':
                stage = 'sending character info'
                send(stream, ready)
                return
            if mode != 'chat':
                raise ValueError('invalid handshake mode')

            stage = 'loading conversation history'
            history_path = CHARACTER_DIR / character_id / 'history.json'
            records = load_history(history_path)
            if chat_param_size(background, '[]') > MAX_CHAT_PARAMS:
                raise ValueError('character background exceeds the workflow packet budget')
            recent = recent_history(records, background)
            while len(encode_line({**ready, 'recent_history': recent})) > MAX_RESPONSE:
                recent = recent[2:]
            ready['recent_history'] = recent
            send(stream, ready)
            if workflow_logs:
                print(f'Chat bridge accepted {character_id}', file=sys.stderr, flush=True)
            while True:
                stage = 'reading T5 message'
                request = json.loads(lines.read(MAX_REQUEST, HANDSHAKE_TIMEOUT, idle_timeout=CHAT_IDLE_TIMEOUT))
                message = request.get('text') if isinstance(request, dict) else None
                if not isinstance(message, str) or not message or '\0' in message or len(message.encode()) > 2048:
                    raise ValueError('invalid text')
                if proc is None:
                    stage = 'starting workflow client'
                    proc = subprocess.Popen([str(DEMO), '--bridge-stdio', '--soul-prompt', background,
                                             '--region', region, '--timeout', '180'],
                                            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                            stderr=None if workflow_logs else subprocess.DEVNULL,
                                            bufsize=0, env=workflow_env)
                    os.set_blocking(proc.stdin.fileno(), False)

                    def receive_workflow(size, timeout):
                        with selectors.DefaultSelector() as selector:
                            selector.register(proc.stdout, selectors.EVENT_READ)
                            if not selector.select(timeout):
                                raise TimeoutError('workflow reply timed out')
                        return os.read(proc.stdout.fileno(), size)

                    workflow_lines = DeadlineLines(receive_workflow)
                stage = 'sending message to workflow client'
                records = load_history(history_path)
                history = compact_json(recent_history(records, background))
                deadline = time.monotonic() + WORKFLOW_TIMEOUT
                send_workflow(proc.stdin, {'text': message, 'history': history}, deadline)
                stage = 'waiting for cloud reply'
                response = json.loads(workflow_lines.read(MAX_RESPONSE, deadline - time.monotonic()))
                reply = response.get('text') if isinstance(response, dict) else None
                if not isinstance(reply, str) or not reply or '\0' in reply:
                    raise ValueError('workflow failed')
                reply.encode('utf-8')
                stage = 'saving conversation history'
                with history_lock(character_id):
                    records = load_history(history_path)
                    records.extend([{'role': 'user', 'content': message},
                                    {'role': 'assistant', 'content': reply}])
                    save_history(history_path, records)
                stage = 'sending reply to T5'
                send(stream, {'text': reply})
        except (ValueError, OSError, EOFError) as error:
            if isinstance(error, EOFError) and stage == 'reading T5 message':
                return
            detail = type(error).__name__
            if stage == 'checking character ID':
                detail = str(error)
            elif stage == 'loading character settings':
                if isinstance(error, FileNotFoundError):
                    detail = 'character JSON file not found'
                elif isinstance(error, UnicodeDecodeError):
                    detail = 'character JSON is not valid UTF-8'
                elif isinstance(error, ValueError):
                    detail = str(error)
                detail = f'{character_id}: {detail}'
            print(f'Chat bridge failed while {stage}: {detail}', file=sys.stderr, flush=True)
            try:
                send(stream, {'error': 'conversation failed; reconnect to start a new session'})
            except (OSError, ValueError):
                pass
        finally:
            if proc:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()


def read_device_credentials(path):
    import serial
    port = serial.Serial(port=None, baudrate=115200, timeout=0.5, exclusive=True)
    port.dtr = False
    port.rts = False
    port.port = path
    port.open()
    try:
        port.reset_input_buffer()
        port.write(b'ywyg_credentials\r\n')
        deadline = time.monotonic() + 10
        pending = b''
        while time.monotonic() < deadline:
            pending += port.read(1024)
            while b'\n' in pending:
                line, pending = pending.split(b'\n', 1)
                if b'YWYG_CREDENTIALS_UNAVAILABLE' in line:
                    raise ValueError('T5 is not activated')
                if b'YWYG_CREDENTIALS:' in line:
                    credentials = json.loads(line.split(b'YWYG_CREDENTIALS:', 1)[1].strip())
                    if not isinstance(credentials, dict):
                        raise ValueError('T5 returned invalid credentials')
                    variables = {name: credentials.get(key) for name, key in CREDENTIAL_FIELDS.items()}
                    if not all(isinstance(value, str) and value for value in variables.values()):
                        raise ValueError('T5 returned incomplete credentials')
                    return variables
            pending = pending[-8192:]
        raise ValueError('no credentials received from T5')
    finally:
        port.close()


@contextmanager
def open_chat_server(listen, port, serial_port):
    if not DEMO.is_file():
        raise ValueError(f'build the workflow client first: {DEMO}')
    with socket.create_server((listen, port), backlog=MAX_CONNECTIONS) as server:
        workflow_env = os.environ.copy()
        if serial_port:
            workflow_env.update(read_device_credentials(serial_port))
        if not all(workflow_env.get(name) for name in CREDENTIAL_FIELDS):
            raise ValueError('set TUYA_DEVICE_ID, TUYA_SECRET_KEY and TUYA_LOCAL_KEY, or use --serial-port')
        yield server, workflow_env


def serve_chat(server, region, workflow_env, workflow_logs=False):
    listen, port = server.getsockname()
    print(f'Chat bridge listening on {listen}:{port}', flush=True)
    slots = threading.BoundedSemaphore(MAX_CONNECTIONS)

    def handle(conn):
        try:
            serve_client(conn, region, workflow_logs, workflow_env=workflow_env)
        finally:
            slots.release()

    while True:
        conn, _ = server.accept()
        if not slots.acquire(blocking=False):
            conn.close()
            continue
        try:
            threading.Thread(target=handle, args=(conn,), daemon=True).start()
        except RuntimeError:
            conn.close()
            slots.release()
            raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--listen', default='0.0.0.0')
    parser.add_argument('--port', type=int, default=DEFAULT_PORT)
    parser.add_argument('--region', default='AY')
    parser.add_argument('--workflow-logs', action='store_true',
                        help='show workflow diagnostics and conversation output on the Mac')
    parser.add_argument('--serial-port', help='read activated device credentials from the T5 USB debug port')
    args = parser.parse_args()
    try:
        with open_chat_server(args.listen, args.port, args.serial_port) as (server, workflow_env):
            serve_chat(server, args.region, workflow_env, args.workflow_logs)
    except (OSError, ValueError, ImportError) as error:
        print(f'Chat bridge: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())

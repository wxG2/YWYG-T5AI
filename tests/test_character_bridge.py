from contextlib import suppress
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import socket
import tempfile
import threading
import time
import unittest
from unittest import mock

from host import chat_bridge


class FakeProcess:
    def __init__(self, args, replies=None):
        self.background = args[args.index('--soul-prompt') + 1]
        read_fd, write_fd = os.pipe()
        self.stdin = os.fdopen(write_fd, 'wb', buffering=0)
        self.input_read = os.fdopen(read_fd, 'rb', buffering=0)
        read_fd, write_fd = os.pipe()
        self.stdout = os.fdopen(read_fd, 'rb', buffering=0)
        with os.fdopen(write_fd, 'wb') as output:
            for reply in ([{'text': 'ok'}] if replies is None else replies):
                output.write(chat_bridge.encode_line(reply))

    def terminate(self):
        self.stdout.close()
        self.stdin.close()
        self.input = self.input_read.read()
        self.input_read.close()

    def wait(self, timeout=None):
        return 0


class CharacterBridgeTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)
        patcher = mock.patch.object(chat_bridge, 'CHARACTER_DIR', self.directory)
        patcher.start()
        self.addCleanup(patcher.stop)

    def put_character(self, identifier, name, greeting):
        directory = self.directory / identifier
        directory.mkdir()
        (directory / 'character.json').write_text(
            json.dumps({'name': name, 'first_greeting': greeting}, ensure_ascii=False),
            encoding='utf-8')
        return directory / 'history.json'

    def conversation(self, handshake, messages=()):
        client, server = socket.socketpair()
        client.settimeout(2)
        with client, server, client.makefile('rwb', buffering=0) as stream:
            thread = threading.Thread(target=chat_bridge.serve_client, args=(server, 'AY'))
            thread.start()
            try:
                chat_bridge.send(stream, handshake)
                limit = (chat_bridge.MAX_VOICE_CONTEXT if handshake.get('mode') == 'voice_context'
                         else chat_bridge.MAX_RESPONSE)
                ready = json.loads(chat_bridge.read_line(stream, limit))
                replies = []
                for message in messages:
                    chat_bridge.send(stream, {'text': message})
                    replies.append(json.loads(chat_bridge.read_line(stream, chat_bridge.MAX_RESPONSE)))
                if handshake.get('mode') == 'info' and ready.get('ready'):
                    thread.join(2)
                    self.assertFalse(thread.is_alive())
                return ready, replies
            finally:
                with suppress(OSError):
                    client.shutdown(socket.SHUT_RDWR)
                thread.join(2)
                self.assertFalse(thread.is_alive())

    def test_loads_legacy_character_and_rejects_unknown_or_invalid_ids(self):
        legacy_id = '0123456789abcdef0123456789abcdef'
        background = '{"name":"legacy"}'
        (self.directory / f'{legacy_id}.json').write_text(background, encoding='utf-8')
        processes = []

        def start(args, **kwargs):
            process = FakeProcess(args)
            processes.append(process)
            return process

        with mock.patch.object(chat_bridge.subprocess, 'Popen', side_effect=start):
            card, replies = self.conversation({'character_id': legacy_id}, ['hello'])
            self.assertEqual(card, {'ready': True, 'name': 'legacy', 'first_greeting': '', 'recent_history': []})
            self.assertEqual(replies, [{'text': 'ok'}])
            for identifier in ['missing_202611262002', '../bad']:
                error, _ = self.conversation({'character_id': identifier})
                self.assertIn('error', error)
        self.assertEqual([process.background for process in processes], [background])
        self.assertTrue((self.directory / legacy_id / 'history.json').is_file())

    def test_idle_or_partial_handshake_does_not_block_other_connections(self):
        self.put_character('a', '小满', '')
        accepted = threading.Event()
        real_serve = chat_bridge.serve_client

        def serve(*args, **kwargs):
            accepted.set()
            real_serve(*args, **kwargs)

        with socket.create_server(('127.0.0.1', 0), backlog=8) as listener:
            listener.settimeout(1.5)
            address = listener.getsockname()

            def run():
                try:
                    chat_bridge.serve_chat(listener, 'AY', {})
                except OSError:
                    pass  # Closing the listener finishes the accept loop.

            with mock.patch.object(chat_bridge, 'serve_client', side_effect=serve):
                server = threading.Thread(target=run, daemon=True)
                server.start()
                try:
                    with socket.create_connection(address, timeout=1) as slow:
                        slow.sendall(b'{')
                        self.assertTrue(accepted.wait(1))
                        with socket.create_connection(address, timeout=1) as fast:
                            started = time.monotonic()
                            fast.sendall(b'{"mode":"info",')
                            fast.sendall(b'"character_id":"a"}\n')
                            with fast.makefile('rb') as stream:
                                self.assertTrue(json.loads(stream.readline())['ready'])
                            self.assertLess(time.monotonic() - started, 1)
                finally:
                    with suppress(OSError):
                        listener.shutdown(socket.SHUT_RDWR)
                    listener.close()
                    server.join(2)

    def test_parallel_voice_commits_are_idempotent(self):
        path = self.put_character('a', '小满', '')
        jobs = [dict(mode='voice_commit', character_id='a', token='test-token',
                     turn_id=f'{i:08x}-89ab-4cde-8123', asr=f'question {i}', reply=f'answer {i}')
                for i in range(8)]
        with mock.patch.dict(os.environ, {'YWYG_VOICE_TOKEN': 'test-token'}):
            with ThreadPoolExecutor(max_workers=8) as pool:
                results = list(pool.map(self.conversation, jobs + jobs))
        self.assertTrue(all(ready == {'ready': True} for ready, _ in results))
        records = chat_bridge.load_history(path)
        self.assertEqual(len(records), len(jobs) * 2)
        self.assertEqual({entry['turn_id'] for entry in records[1::2]},
                         {job['turn_id'] for job in jobs})

    def test_line_reader_uses_absolute_deadline_and_preserves_next_frame(self):
        reader = chat_bridge.DeadlineLines(lambda size, timeout: b'{}\n[]\n')
        self.assertEqual(reader.read(8, 1), b'{}\n')
        self.assertEqual(reader.read(8, 1), b'[]\n')
        clock = [0.0]

        def drip(size, timeout):
            clock[0] += 0.4
            return b' '

        with mock.patch.object(chat_bridge.time, 'monotonic', side_effect=lambda: clock[0]):
            with self.assertRaises(TimeoutError):
                chat_bridge.DeadlineLines(drip).read(32, 1)

    def test_history_updates_per_turn_and_survives_reopen_without_leaking(self):
        a = self.put_character('a', '小满', '你好！')
        b = self.put_character('b', '小飞', '早上好！')
        processes = []

        def start(args, **kwargs):
            replies = [{'text': '记住了'}, {'text': '小明'}] if not processes else [{'text': 'ok'}]
            process = FakeProcess(args, replies)
            processes.append(process)
            return process

        first_turn = [{'role': 'user', 'content': '我叫小明'}, {'role': 'assistant', 'content': '记住了'}]
        with mock.patch.object(chat_bridge.subprocess, 'Popen', side_effect=start):
            card, replies = self.conversation({'character_id': 'a'}, ['我叫小明', '我叫什么？'])
            self.assertEqual(card, {'ready': True, 'name': '小满', 'first_greeting': '你好！', 'recent_history': []})
            self.assertEqual(replies, [{'text': '记住了'}, {'text': '小明'}])
            stored = json.loads(a.read_text(encoding='utf-8'))
            self.assertEqual(stored, first_turn + [
                {'role': 'user', 'content': '我叫什么？'}, {'role': 'assistant', 'content': '小明'}])
            reopened, _ = self.conversation({'character_id': 'a'}, ['还记得吗？'])
            other, _ = self.conversation({'character_id': 'b'}, ['我叫什么？'])
            self.assertEqual(reopened['recent_history'], stored)
            self.assertEqual(other['recent_history'], [])
        histories = [
            [json.loads(json.loads(line)['history']) for line in process.input.splitlines()]
            for process in processes
        ]
        self.assertEqual(histories, [[[], first_turn], [stored], [[]]])
        self.assertEqual([json.loads(process.background)['name'] for process in processes], ['小满', '小满', '小飞'])
        self.assertEqual(json.loads(b.read_text(encoding='utf-8')), [
            {'role': 'user', 'content': '我叫什么？'}, {'role': 'assistant', 'content': 'ok'}])

    def test_max_size_reply_preserves_utf8_and_newlines(self):
        path = self.put_character('a', '小满', '你好！')
        sample = Path(__file__).with_name('chat_reply.txt').read_text(encoding='utf-8')
        ending = '尾行已到。'
        frame_size = len(chat_bridge.encode_line({'text': ''}))
        sample_size = len(chat_bridge.encode_line({'text': sample})) - frame_size
        capacity = chat_bridge.MAX_RESPONSE - frame_size - len(ending.encode('utf-8'))
        copies, padding = divmod(capacity, sample_size)
        reply = sample * copies + 'x' * padding + ending
        self.assertEqual(len(chat_bridge.encode_line({'text': reply})), chat_bridge.MAX_RESPONSE)

        def start(args, **kwargs):
            return FakeProcess(args, [{'text': reply}])

        with mock.patch.object(chat_bridge.subprocess, 'Popen', side_effect=start):
            _, replies = self.conversation({'character_id': 'a'}, ['请回复固定文本。'])
        self.assertEqual(replies, [{'text': reply}])
        self.assertEqual(json.loads(path.read_text(encoding='utf-8'))[-1]['content'], reply)

    def test_info_does_not_read_history_or_launch_workflow(self):
        path = self.put_character('a', '小满', '你好！')
        path.write_text('invalid history', encoding='utf-8')
        with mock.patch.object(chat_bridge.subprocess, 'Popen') as start:
            info, _ = self.conversation({'character_id': 'a', 'mode': 'info', 'token': 'unused'})
            self.assertEqual(info, {'ready': True, 'name': '小满', 'first_greeting': '你好！'})
            error, _ = self.conversation({'character_id': 'a'})
            self.assertIn('error', error)
            start.assert_not_called()
        self.assertEqual(path.read_text(encoding='utf-8'), 'invalid history')

    def test_failed_turn_does_not_write_history(self):
        path = self.put_character('a', '小满', '你好！')
        path.write_text('[]\n', encoding='utf-8')
        with mock.patch.object(chat_bridge.subprocess, 'Popen',
                               side_effect=lambda args, **kwargs: FakeProcess(args, [{'error': 'failed'}])):
            _, replies = self.conversation({'character_id': 'a'}, ['我叫小明'])
        self.assertIn('error', replies[0])
        self.assertEqual(path.read_text(encoding='utf-8'), '[]\n')

    def test_history_window_keeps_complete_turns_under_both_byte_limits(self):
        def turns(text):
            return [{'role': role, 'content': text} for role in ('user', 'assistant')]

        records = [record for i in range(12) for record in turns(str(i))]
        self.assertEqual(chat_bridge.recent_history(records, '{}'), records[-20:])
        records = turns('汉' * 1000) + turns('最近')
        self.assertEqual(chat_bridge.recent_history(records, '{}'), records[-2:])
        escaped = turns('"' * 1000)
        background = json.dumps({'name': 'a', 'prompt': 'b' * 11900})
        self.assertLess(len(chat_bridge.compact_json(escaped).encode('utf-8')), 6000)
        self.assertEqual(chat_bridge.recent_history(escaped + turns('最近'), background), turns('最近'))

    def test_voice_history_is_authorized_idempotent_and_shared_with_text(self):
        path = self.put_character('a', '小满', '你好！')
        other = self.put_character('b', '小飞', '早上好！')
        token = 'test-token'
        context = {'mode': 'voice_context', 'character_id': 'a', 'token': token}
        commit = dict(context, mode='voice_commit', turn_id='01234567-89ab-4cde-8123',
                      asr='我叫小明', reply='记住了')
        with mock.patch.dict(os.environ, {'YWYG_VOICE_TOKEN': token}):
            with mock.patch.object(chat_bridge.subprocess, 'Popen') as start:
                rejected, _ = self.conversation(dict(context, token='wrong'))
                self.assertIn('error', rejected)
                rejected, _ = self.conversation(dict(commit, reply=''))
                self.assertIn('error', rejected)
                self.assertFalse(path.exists())
                for _ in range(2):
                    self.assertEqual(self.conversation(commit)[0], {'ready': True})
                rejected, _ = self.conversation(dict(commit, reply='其他回复'))
                self.assertIn('error', rejected)
                reopened, _ = self.conversation(context)
                isolated, _ = self.conversation(dict(context, character_id='b'))
                start.assert_not_called()
            self.assertEqual(json.loads(reopened['character_bg'])['name'], '小满')
            self.assertEqual(json.loads(isolated['history']), [])
            self.assertFalse(other.exists())
            stored = json.loads(path.read_text(encoding='utf-8'))
            self.assertEqual(stored, [{'role': 'user', 'content': '我叫小明'},
                                      {'role': 'assistant', 'content': '记住了', 'turn_id': commit['turn_id']}])
            expected = [{'role': 'user', 'content': '我叫小明'}, {'role': 'assistant', 'content': '记住了'}]
            self.assertEqual(json.loads(reopened['history']), expected)
            with mock.patch.object(chat_bridge.subprocess, 'Popen', side_effect=lambda *a, **kw: FakeProcess(a[0])):
                text, replies = self.conversation({'character_id': 'a'}, ['我叫什么？'])
            self.assertEqual(text['recent_history'], expected)
            self.assertEqual(replies, [{'text': 'ok'}])

    def test_voice_bridge_carries_context_and_transcripts_over_legacy_limits(self):
        path = self.put_character('a', '小满', '你好！')
        background = json.dumps({'name': '小满', 'system_prompt': '甲' * 2950}, ensure_ascii=False)
        (path.parent / 'character.json').write_text(background, encoding='utf-8')
        token = 'test-token'
        context = {'mode': 'voice_context', 'character_id': 'a', 'token': token}
        asr = '乙' * 895
        reply = '丙' * 905
        commit = dict(context, mode='voice_commit', turn_id='01234567-89ab-4cde-8123', asr=asr, reply=reply)
        with mock.patch.dict(os.environ, {'YWYG_VOICE_TOKEN': token}):
            self.assertGreater(len(chat_bridge.encode_line(commit)), chat_bridge.MAX_REQUEST)
            self.assertEqual(self.conversation(commit)[0], {'ready': True})
            returned, _ = self.conversation(context)
            self.assertGreater(len(chat_bridge.encode_line(returned)), chat_bridge.MAX_RESPONSE)
            self.assertEqual(returned['character_bg'], background)
            self.assertLessEqual(chat_bridge.chat_param_size(background, returned['history']), chat_bridge.MAX_CHAT_PARAMS)
            self.assertEqual(json.loads(returned['history']), [{'role': 'user', 'content': asr},
                                                               {'role': 'assistant', 'content': reply}])


if __name__ == '__main__':
    unittest.main()

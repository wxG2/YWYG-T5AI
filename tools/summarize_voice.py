"""Summarize per-attempt and per-turn T5 voice timings from a serial log."""

import argparse
import math
from pathlib import Path
import re
from statistics import median

ATTEMPT = 'Voice attempt '
TURN = 'Voice metrics '
FIELDS = (
    'queue_ms', 'lookup_ms', 'elapsed_ms', 'connect_ms', 'session_ms', 'event_start_ms',
    'audio_end_ms', 'event_end_ms', 'session_close_ms',
    'mic_ms', 'tail_ms', 'send_total_ms', 'max_send_ms', 'asr_final_ms', 'nlg_first_ms',
    'tts_ms', 'speaker_ms',
    'release_to_play_ms', 'tts_gap_ms', 'feed_gap_ms', 'speaker_max_ms',
    'rx_ring_wait_ms', 'queue_peak', 'upload_bytes_sec',
)
LEGACY_INPUT = re.compile(r'Voice turn ([\w-]+) input sent: mic \d+/\d+ bytes, '
                          r'queue peak (\d+) bytes, max send (\d+) ms(?:, tail upload (\d+) ms)?')
LEGACY_PLAY = re.compile(r'Voice turn ([\w-]+) playback: first TTS (\d+) ms, first speaker feed '
                         r'(\d+) ms after input sent, max feed gap (\d+) ms')
LEGACY_COMPLETE = re.compile(r'Voice turn ([\w-]+) complete:')


def read_records(lines, marker):
    for line in lines:
        _, found, fields = line.partition(marker)
        if found:
            values = dict((key, int(value)) for key, value in re.findall(r'\b(\w+)=(-?\d+)\b', fields))
            if values.get('ok') in (0, 1):
                yield values


def legacy_records(lines):
    by_id = {}
    for line in lines:
        for pattern, keys in ((LEGACY_INPUT, ('queue_peak', 'max_send_ms', 'tail_ms')),
                              (LEGACY_PLAY, ('tts_ms', 'speaker_ms', 'feed_gap_ms')),
                              (LEGACY_COMPLETE, ())):
            match = pattern.search(line)
            if match:
                turn = by_id.setdefault(match[1], {'ok': 0})
                turn.update({key: int(value) for key, value in zip(keys, match.groups()[1:]) if value})
                if pattern is LEGACY_COMPLETE:
                    turn['ok'] = 1
    failures = sum('Voice job ended:' in line for line in lines)
    if not failures:
        failures = sum('Voice turn failed:' in line for line in lines)
    missing = max(0, failures - sum(not row['ok'] for row in by_id.values()))
    return list(by_id.values()) + [{'ok': 0}] * missing


def summarize(path):
    lines = path.read_text(encoding='utf-8', errors='replace').splitlines()
    attempts = list(read_records(lines, ATTEMPT))
    turns = list(read_records(lines, TURN))
    if not (attempts or turns):
        turns = legacy_records(lines)
        if turns:
            print('Legacy counts reflect emitted logs; add any missing attempts from the test tally.')
    denominator = attempts or turns
    successes = sum(row['ok'] for row in denominator)
    if denominator:
        print(f'{path}: {successes}/{len(denominator)} successful '
              f'({successes / len(denominator):.1%})')
    else:
        print(f'{path}: no voice records')
    groups = [('successful turns', True)] if successes else []
    if successes < len(denominator):
        groups.append(('all observed stages', False))
    for title, success_only in groups:
        print(f'{title:22} {"n":>5} {"P50":>10} {"P95":>10}')
        for key in FIELDS:
            source = attempts if key in ('queue_ms', 'lookup_ms') or not turns else turns
            samples = sorted(row[key] for row in source
                             if (not success_only or row['ok']) and row.get(key, -1) >= 0)
            if samples:
                print(f'{key:22} {len(samples):5} {median(samples):10g} '
                      f'{samples[math.ceil(.95 * len(samples)) - 1]:10g}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path, nargs='+')
    for log in parser.parse_args().log:
        summarize(log)

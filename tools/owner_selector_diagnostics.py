"""Decode guest observations from a closed owner-selector V4 channel."""
import struct

EVENTS = ('begin', 'exhausted', 'offer', 'resolve')
PHASES = ('before_send', 'sent', 'batch')
REASONS = (
    None, 'sequence_limit', 'start_clock', 'wake_seek', 'wake_write', 'wake_short',
    'wait_clock', 'deadline', 'stale_header', 'reply_header', 'changed_input',
    'batch_context', 'rank_context', 'draw_shape', 'draw_header', 'rank_shape',
    'transition_shape', 'disagreement', 'batch_missing',
)
UNTIMED = {'wake_seek', 'wake_write', 'wake_short', 'wait_clock'}
SIZE = 2336


def diagnostics(channel):
    """Preserve the reply at stop independently of a later worker publication."""
    if len(channel) != SIZE or struct.unpack_from('<3I', channel) != (0x31534f4d, 4, SIZE):
        raise ValueError('Expected an owner-selector V4 channel')
    requests, final_reply, mode = struct.unpack_from('<3I', channel, 16)
    failed, mismatched = struct.unpack_from('<2I', channel, 140)
    frequency, deadline = struct.unpack_from('<2I', channel, 2220)
    if not frequency or not deadline or not 1 <= mode <= 4:
        raise ValueError('Missing selector timing configuration')
    reason, event, count, slot, sequence, reply, phase, ticks, error, drawn, local = struct.unpack_from(
        '<11I', channel, 2292)
    if (reason >= len(REASONS) or failed + mismatched != int(bool(reason))
            or mismatched != int(REASONS[reason] == 'disagreement')):
        raise ValueError('Inconsistent selector stop')
    stop = None
    missing = 0
    if reason:
        cause = REASONS[reason]
        if (not 1 <= event <= 4 or phase >= len(PHASES) or sequence > 1000000 or drawn > 1
                or (drawn and event != 4) or (event == 4 and mode != 4)
                or (phase == 2 and event != 2) or (error and cause not in ('wake_seek', 'wake_write'))
                or (cause in UNTIMED | {'deadline'} and phase != 1)
                or (cause == 'deadline') != (ticks >= deadline)
                or ((phase != 1 or cause in UNTIMED) and ticks)):
            raise ValueError('Inconsistent selector failure details')
        measured = phase == 1 and cause not in UNTIMED
        missing = int(cause == 'deadline' or cause in UNTIMED)
        stop = dict(reason=cause, event=EVENTS[event-1], phase=PHASES[phase], count=count,
                    slot=slot, sequence=sequence, reply_at_stop=reply,
                    elapsed_ms=ticks * 1000 / frequency if measured else None,
                    win32_error=error, draw_already_taken=bool(drawn))
    elif any(channel[2292:]):
        raise ValueError('Unexpected selector failure details')
    timing = {}
    for name, (samples, peak, low, high) in zip(EVENTS, struct.iter_unpack('<4I', channel[2228:2292])):
        total = low + (high << 32)
        if peak >= deadline or not peak <= total <= peak * samples:
            raise ValueError('Inconsistent selector reply timing')
        timing[name] = dict(samples=samples, peak_ms=peak * 1000 / frequency if samples else None,
                            mean_ms=total * 1000 / frequency / samples if samples else None)
    if (REASONS[reason] not in ('stale_header', 'reply_header', 'draw_header')
            and sum(t['samples'] for t in timing.values()) + missing != requests):
        raise ValueError('Missing selector reply timings')
    return dict(mode=mode, requests=requests, final_reply=final_reply, frequency=frequency,
                deadline_ms=deadline * 1000 / frequency, timing=timing, stop=stop,
                local_after_stop=local)

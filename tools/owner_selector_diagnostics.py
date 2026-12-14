"""Decode guest observations from a closed owner-selector V4 through V8 channel."""
import struct

EVENTS = ('begin', 'exhausted', 'offer', 'resolve', 'kind6_proposal', 'kind6_search')
PHASES = ('before_send', 'sent', 'batch')
REASONS = (
    None, 'sequence_limit', 'start_clock', 'wake_seek', 'wake_write', 'wake_short',
    'wait_clock', 'deadline', 'stale_header', 'reply_header', 'changed_input',
    'batch_context', 'rank_context', 'draw_shape', 'draw_header', 'rank_shape',
    'transition_shape', 'disagreement', 'batch_missing',
)
UNTIMED = {'wake_seek', 'wake_write', 'wake_short', 'wait_clock'}
V4_SIZE = 2336
V5_SIZE = 3360
SIZE = 3432
V7_SIZE = 1171328
V8_SIZE = 1318928
HISTORY = 16
NS = 1_000_000_000


def exchange_history(channel, frequency, deadline, requests, reply, stop, kind6_deadline=None):
    """Align monotonic ns to QPC using causal bounds, without assuming a common epoch."""
    rows = []
    anchors = []
    max_event = 6 if kind6_deadline is not None else 4
    for seq in range(max(1, requests - HISTORY + 1), requests + 1):
        offset = V4_SIZE + (seq - 1) % HISTORY * 64
        (guest, event, start, polls, first, previous, last, ack,
         worker, received, before, after) = struct.unpack_from('<2IQ6I3Q', channel, offset)
        row_deadline = kind6_deadline if event >= 5 else deadline
        if (guest != seq or not 1 <= event <= max_event
                or (not polls and (first or previous or last or ack))
                or (polls == 1 and (previous or first != last))
                or (polls >= 2 and not first <= previous <= last)
                or (polls == 2 and first != previous)
                or (ack and (ack - 1 < last or last >= row_deadline or seq > reply))):
            raise ValueError('Inconsistent selector poll history')
        row = dict(sequence=seq, event=EVENTS[event-1], start_qpc=start, polls=polls,
                   first_poll_ms=first * 1000 / frequency if polls else None,
                   previous_poll_ms=previous * 1000 / frequency if polls > 1 else None,
                   last_poll_ms=last * 1000 / frequency if polls else None,
                   acquired_ms=(ack-1) * 1000 / frequency if ack else None,
                   worker=None)
        rows.append(row)
        # The worker can be stopped after releasing the reply but before
        # completing this slot. Never consume old or partially replaced stamps.
        if worker != seq or not (received and before and after):
            continue
        if worker > reply or not received <= before <= after:
            raise ValueError('Inconsistent selector worker history')
        row['worker'] = dict(received_ns=received, publishing_ns=before, published_ns=after,
                             processing_ms=(before-received) / 1e6,
                             publication_window_ms=(after-before) / 1e6)
        if ack:
            # start <= receipt <= pre-release <= post-acquire. Poll time is
            # sampled BEFORE acquire, and post-release can follow post-acquire.
            # Keep integer arithmetic in ns * frequency, with one QPC tick slack.
            anchors.append((before * frequency - (start + ack) * NS,
                            received * frequency - (start - 1) * NS))

    result = dict(exchanges=rows, anchors=len(anchors), offset_width_ms=None)
    timed_out = stop and stop['reason'] == 'deadline'
    if timed_out:
        if (not rows or stop['sequence'] != requests or stop['event'] != rows[-1]['event']
                or rows[-1]['last_poll_ms'] != stop['elapsed_ms'] or rows[-1]['acquired_ms'] is not None):
            raise ValueError('Deadline does not match last selector poll')
        result['deadline_outcome'] = 'unknown'
    if not anchors:
        return result
    low = max(a[0] for a in anchors)
    high = min(a[1] for a in anchors)
    if low > high or any(a['start_qpc'] > b['start_qpc'] for a, b in zip(rows, rows[1:])):
        result['clock_conflict'] = True
        return result
    scale = frequency * 1_000_000
    result['offset_width_ms'] = (high-low) / scale
    if any(row['worker'] and row['worker']['received_ns'] * frequency
           < row['start_qpc'] * NS + low - NS for row in rows):
        result['clock_conflict'] = True
        return result
    for row in rows:
        worker = row['worker']
        if not worker:
            continue
        origin = row['start_qpc'] * NS
        earliest = worker['received_ns'] * frequency - origin - high - NS
        latest = worker['received_ns'] * frequency - origin - low + NS
        worker['receipt_ms'] = [max(0, earliest) / scale, latest / scale]
        start = worker['publishing_ns'] * frequency - origin - high - NS
        end = worker['published_ns'] * frequency - origin - low + NS
        worker['publication_ms'] = [max(0, start) / scale, end / scale]
        if timed_out and row is rows[-1] and len(anchors) >= 2:
            stop_deadline = kind6_deadline if row['event'] in ('kind6_proposal', 'kind6_search') else deadline
            if end < stop_deadline * NS:
                if stop['reply_at_stop'] != requests:
                    result['clock_conflict'] = True
                    return result
                result['deadline_outcome'] = 'published_before_deadline'
            elif start >= stop_deadline * NS:
                result['deadline_outcome'] = 'published_after_deadline'
            else:
                result['deadline_outcome'] = 'overlap'
    return result


def diagnostics(channel):
    """Preserve the reply at stop independently of a later worker publication."""
    version = {V4_SIZE: 4, V5_SIZE: 5, SIZE: 6, V7_SIZE: 7, V8_SIZE: 8}.get(len(channel))
    if not version or struct.unpack_from('<3I', channel) != (0x31534f4d, version, len(channel)):
        raise ValueError('Expected an owner-selector V4 through V8 channel')
    requests, final_reply, mode = struct.unpack_from('<3I', channel, 16)
    failed, mismatched = struct.unpack_from('<2I', channel, 140)
    frequency, deadline = struct.unpack_from('<2I', channel, 2220)
    valid_mode = mode == 6 if version >= 7 else 1 <= mode <= (5 if version == 6 else 4)
    kind6_deadline = struct.unpack_from('<I', channel, V7_SIZE + 24)[0] if version == 8 else None
    if not frequency or not deadline or not valid_mode or (version == 8 and not kind6_deadline):
        raise ValueError('Missing selector timing configuration')
    reason, event, count, slot, sequence, reply, phase, ticks, error, drawn, local = struct.unpack_from(
        '<11I', channel, 2292)
    if (reason >= len(REASONS) or failed + mismatched != int(bool(reason))
            or mismatched != int(REASONS[reason] == 'disagreement')):
        raise ValueError('Inconsistent selector stop')
    stop = None
    missing = 0
    max_event = 6 if version == 8 else 4
    if reason:
        cause = REASONS[reason]
        stop_deadline = kind6_deadline if (version == 8 and event >= 5) else deadline
        if (not 1 <= event <= max_event or phase >= len(PHASES) or sequence > 1000000 or drawn > 1
                or (drawn and event != 4) or (event == 4 and mode < 4)
                or (phase == 2 and event != 2) or (error and cause not in ('wake_seek', 'wake_write'))
                or (cause in UNTIMED | {'deadline'} and phase != 1)
                or (cause == 'deadline') != (ticks >= stop_deadline)
                or ((phase != 1 or cause in UNTIMED) and ticks)):
            raise ValueError('Inconsistent selector failure details')
        measured = phase == 1 and cause not in UNTIMED
        missing = int(cause == 'deadline' or cause in UNTIMED)
        stop = dict(reason=cause, event=EVENTS[event-1], phase=PHASES[phase], count=count,
                    slot=slot, sequence=sequence, reply_at_stop=reply,
                    elapsed_ms=ticks * 1000 / frequency if measured else None,
                    win32_error=error, draw_already_taken=bool(drawn))
    elif any(channel[2292:V4_SIZE]):
        raise ValueError('Unexpected selector failure details')
    timing = {}
    for name, (samples, peak, low, high) in zip(EVENTS[:4], struct.iter_unpack('<4I', channel[2228:2292])):
        total = low + (high << 32)
        if peak >= deadline or not peak <= total <= peak * samples:
            raise ValueError('Inconsistent selector reply timing')
        timing[name] = dict(samples=samples, peak_ms=peak * 1000 / frequency if samples else None,
                            mean_ms=total * 1000 / frequency / samples if samples else None)
    if version == 8:
        for name, (samples, peak, low, high) in zip(EVENTS[4:], struct.iter_unpack('<4I', channel[V7_SIZE + 28:V7_SIZE + 60])):
            total = low + (high << 32)
            if peak >= kind6_deadline or not peak <= total <= peak * samples:
                raise ValueError('Inconsistent kind-6 reply timing')
            timing[name] = dict(samples=samples, peak_ms=peak * 1000 / frequency if samples else None,
                                mean_ms=total * 1000 / frequency / samples if samples else None)
    if (REASONS[reason] not in ('stale_header', 'reply_header', 'draw_header')
            and sum(t['samples'] for t in timing.values()) + missing != requests):
        raise ValueError('Missing selector reply timings')
    result = dict(mode=mode, requests=requests, final_reply=final_reply, frequency=frequency,
                  deadline_ms=deadline * 1000 / frequency, timing=timing, stop=stop,
                  local_after_stop=local)
    if version == 7:
        _, completed, declined, draws = struct.unpack_from('<4I', channel, SIZE)
        if draws > completed or completed + declined > requests:
            raise ValueError('Inconsistent kind-6 counters')
        result['kind6'] = dict(completed=completed, declined=declined, draws=draws)
    elif version == 8:
        _, completed, declined, draws = struct.unpack_from('<4I', channel, SIZE)
        filtered, _, _, _, initial_applied, resumed_applied, search_declined = struct.unpack_from(
            '<7I', channel, V7_SIZE + 60)
        proposals = completed + filtered + declined
        searches = initial_applied + resumed_applied + search_declined
        if (draws > completed or proposals + searches > requests
                or proposals > timing['kind6_proposal']['samples']
                or searches > timing['kind6_search']['samples']):
            raise ValueError('Inconsistent kind-6 counters')
        result['kind6_deadline_ms'] = kind6_deadline * 1000 / frequency
        result['kind6'] = dict(completed=completed, filtered=filtered, declined=declined, draws=draws,
                               initial_applied=initial_applied, resumed_applied=resumed_applied,
                               search_declined=search_declined)
    if version >= 6 and mode >= 5:
        values = struct.unpack_from('<5I', channel, V5_SIZE + 52)
        starts = sum(values[:3])
        ends = sum(values[3:])
        if starts > requests or ends > starts or (not reason and ends != starts):
            raise ValueError('Inconsistent owner sweep counts')
        result['sweeps'] = dict(zip(('started', 'resumed', 'imported', 'yielded', 'finished'), values))
    if version >= 5:
        result['history'] = exchange_history(channel, frequency, deadline, requests, final_reply, stop, kind6_deadline)
    return result

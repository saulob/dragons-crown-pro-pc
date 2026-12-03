"""DEBUG_SAULO development helper: summarizes a Cooking Camp capture (dragons_crown_pro_<N>_cooking_capture*.jsonl).

Usage: python tools/cooking_capture_report.py [--recipes | --recovery] <capture.jsonl> [<capture.jsonl> ...]

Prints participants, observed actions per actor, input-to-confirmation timing, AI flow results, failures and recoveries,
hover/target mismatches, native state transitions, the recipe decisions (profile and Gourmet assignment, rankings,
ingredients, cookware, seasonings, expected versus derived bonuses, fallbacks, recipients) and the targeting and recovery
summary (search time, inaccessible objects, plate fairness and eligibility, eating counts, seasoning and removal quality,
estimated versus actual completion). --recipes or --recovery print only that section; several files add a comparison
table across camps and seeds. Captures without the newer events still work. Reads the files only; writes nothing.
"""
import collections
import json
import statistics
import sys


def load(path):
    with open(path, encoding='utf-8') as f:
        for number, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                continue
            try:
                yield json.loads(line)
            except json.JSONDecodeError as error:
                print(f'line {number}: not JSON ({error})')


def station_report(events):
    """Station interactions: native sub 14 clicks, AI station presses and whether the game answered them."""
    controls = {}
    cursor = {}
    sub14 = []
    for e in events:
        if e['ev'] == 'OBJECT_DISCOVERED' and e.get('group') == 'A' and 'stir_control' in e:
            controls[e['unit']] = (e['stir_control'], e['remove_control'])
        elif e['ev'] in ('CURSOR_MOVE', 'CURSOR_STILL'):
            cursor[e['seat']] = e.get('unit')
        elif e['ev'] == 'NATIVE_MESSAGE' and e.get('class') == 'CAMPCMD' and e.get('sub') == 14:
            seat = e.get('sender_seat')
            sub14.append((e['f'], seat))
            print(f"sub 14 frame {e['f']} seat {seat} cursor {cursor.get(seat)}")
    presses = [e for e in events if e['ev'] == 'BUTTON_PRESS_REQUESTED' and e.get('action') in ('STIR', 'REMOVE_DISH', 'SERVE_DISH', 'EAT')]
    if presses:
        answered = 0
        print(f'\nAI handler presses: {len(presses)}')
        for e in presses:
            hit = any(seat == e['seat'] and 0 <= f - e['f'] <= 15 for f, seat in sub14)
            answered += hit
            inside = ''
            if e.get('hover_unit') in controls and e['action'] in ('STIR', 'REMOVE_DISH'):
                r = controls[e['hover_unit']][0 if e['action'] == 'STIR' else 1]
                x, y = e['cursor']
                inside = f" inside_control={r[0] <= x <= r[2] and r[1] <= y <= r[3]}"
            print(f"  frame {e['f']} seat {e['seat']} {e['action']} cursor {e['cursor']} hover {e.get('hover_unit')} sub14_followed={hit}{inside}")
        print(f'  presses followed by sub 14: {answered}')
    branches = collections.Counter((e['ev'], e.get('seat'), e.get('branch')) for e in events if e['ev'].endswith('_HANDLER_ENTERED') or
                                   e['ev'].endswith('_HANDLER_REJECTED') or e['ev'].endswith('_COMMAND_GENERATED'))
    for (ev, seat, branch), count in sorted(branches.items(), key=str):
        print(f'  {ev} seat {seat}: {branch} x{count}')
    diagnoses = collections.Counter((e.get('seat'), e.get('action'), e.get('category')) for e in events if e['ev'] == 'FAIL_DIAGNOSIS')
    for (seat, action, category), count in diagnoses.most_common():
        print(f'  diagnosis seat {seat} {action}: {category} x{count}')


def summarize(values):
    values = sorted(values)
    if not values:
        return 'n=0'
    return f'n={len(values)} mean={statistics.mean(values):.0f} median={statistics.median(values):.0f} max={values[-1]:.0f}'


def metrics_report(events):
    """Action durations, travel efficiency, verified-point cache use, cooking estimates, stir dispatch and idle time."""
    metrics = [e for e in events if e['ev'] == 'ACTION_METRICS']
    if metrics:
        print('\naction metrics (frames; distances in cursor units):')
        for action in sorted({e.get('action') for e in metrics}):
            rows = [e for e in metrics if e.get('action') == action and e.get('result') == 'confirmed']
            if not rows:
                continue
            print(f"  {action}: total {summarize([e['total_frames'] for e in rows])} | acquire {summarize([e['acquire_frames'] for e in rows])} "
                  f"| path {summarize([e['path_distance'] for e in rows])} | excess {summarize([e['excess_distance']  for e in rows])} "
                  f"| search rounds {sum(e['search_rounds'] for e in rows)} | target changes {sum(e['target_changes'] for e in rows)}")
        cache = collections.Counter(e.get('cache') for e in metrics)
        print('  verified-point cache:', dict(cache))
        failed = collections.Counter(e.get('action') for e in metrics if e.get('result') == 'failed')
        if failed:
            print('  failed actions:', dict(failed))
    serves = [e for e in events if e['ev'] == 'ACTION_METRICS' and e.get('action') == 'SERVE_DISH' and e.get('result') == 'confirmed']
    for e in serves:
        print(f"  serve seat {e['seat']} frame {e['f']}: {e['total_frames']} frames, acquire {e['acquire_frames']}, travel {e['travel_frames']}, "
              f"path {e['path_distance']} direct {e['direct_distance']}, search {e['search_rounds']}, changes {e['target_changes']}, cache {e['cache']}")
    timing = [e for e in events if e['ev'] == 'DISH_TIMING']
    ready = [e for e in timing if 'actual_ready_frames' in e]
    if ready:
        print('\ncooking estimates (frames): ready estimated vs actual')
        for e in ready:
            print(f"  seat {e['seat']} item {e['item']} stirs {e['stirs']}: estimated {e['estimated_ready_frames']} actual {e['actual_ready_frames']}")
    cycles = [e for e in timing if 'actual_cycle_frames' in e]
    if cycles:
        errors = [e['actual_cycle_frames'] - e['estimated_cycle_frames'] for e in cycles]
        print(f"  cycle pick->serve: actual {summarize([e['actual_cycle_frames'] for e in cycles])}, estimate error (actual - estimate) {summarize(errors)}")
    rejections = [e for e in events if e['ev'] == 'TIME_REJECTION']
    for e in rejections[:12]:
        print(f"  time rejection seat {e['seat']} frame {e['f']}: remaining {e['remaining_frames']} fastest {e['fastest_estimate_frames']} margin {e['finish_margin_frames']}")
    second = collections.Counter((e['seat'], e['free_cookware'], e['companions_needing_cookware'], e['player_reserve']) for e in events if e['ev'] == 'SECOND_COOKWARE_REJECTED')
    for key, count in second.items():
        print(f'  second cookware rejected seat {key[0]} free {key[1]} companions {key[2]} player {key[3]} x{count}')

    sub14 = collections.Counter(); sub4 = collections.Counter()
    for e in events:
        if e['ev'] == 'NATIVE_MESSAGE' and e.get('class') == 'CAMPCMD' and e.get('sender_seat', -1) > 0:
            if e['sub'] == 14:
                sub14[e['sender_seat']] += 1
            if e['sub'] == 4 and e.get('mode') == 2:
                sub4[e['sender_seat']] += 1
    if sub14:
        print('\nstir dispatch per CPU seat (native sub 14 clicks / sub 4 stir requests / stirs confirmed by cookware state):')
        confirmed = collections.Counter(e['seat'] for e in events if e['ev'] == 'CONFIRM' and e.get('native_action') == 'STIR')
        for seat in sorted(sub14):
            print(f'  seat {seat}: sub14 {sub14[seat]} sub4 {sub4[seat]} confirmed {confirmed[seat]}')
    for e in events:
        if e['ev'] == 'SEAT_REPORT' and 'idle_by_reason_seconds' in e:
            print(f"  seat {e['seat']} idle by reason {e['idle_by_reason_seconds']} serve {e.get('serve_frames')} cache {e.get('cache')}")
        if e['ev'] == 'CAMP_REPORT':
            print(f"  camp: plate fills (meals received) {e.get('plate_fills')} bites eaten {e.get('bites_eaten')}")
    changes = collections.Counter((e['plate_seat'], e['to']) for e in events if e['ev'] == 'PLATE_AVAILABILITY')
    if changes:
        print('  plate availability changes:', dict(sorted(changes.items())))


BONUS_NAMES = ('HP', 'ATK', 'DEF', 'SCORE')


def bonus_total(rows, key):
    total = [0, 0, 0, 0]
    for e in rows:
        for i, v in enumerate(e.get(key) or []):
            total[i] += v
    return total


def recipe_summary(events):
    """The numbers one capture contributes to the comparison table."""
    selected = [e for e in events if e['ev'] == 'RECIPE_SELECTED']
    estimates = [e for e in events if e['ev'] == 'BONUS_ESTIMATE']
    observed = [e for e in events if e['ev'] == 'BONUS_OBSERVED']
    start = events[0]
    return {
        'camp': start.get('camp'), 'seed': start.get('seed', '-'),
        'gourmet': sorted({e['seat'] for e in events if e['ev'] == 'GOURMET_ASSIGNED'}),
        'selected': len(selected), 'special': sum(1 for e in selected if e.get('special')),
        'fallbacks': sum(1 for e in events if e['ev'] == 'RECIPE_FALLBACK'),
        'completed': len(estimates), 'estimated': bonus_total(estimates, 'bonus_percent'),
        'observed': bonus_total(observed, 'bonus_percent'),
    }


def recipe_report(events):
    """Recipe decisions: assignment, rankings, ingredients, cookware, seasonings, bonuses, fallbacks and recipients."""
    if not any(e['ev'].startswith('RECIPE_') or e['ev'] in ('GOURMET_ASSIGNED', 'BONUS_ESTIMATE') for e in events):
        print('\nno recipe events in this capture (older schema)')
        return
    print('\nprofile assignment:')
    profiles = {}
    for e in events:
        if e['ev'] == 'FLOW_ASSIGNED':
            profiles[e['seat']] = (e.get('flow') or e.get('profile'), e.get('class'))
    for e in events:
        if e['ev'] == 'SEAT_REPORT':
            profiles[e['seat']] = (e.get('flow'), e.get('class'))
    for seat, (flow, klass) in sorted(profiles.items()):
        print(f'  seat {seat} {klass}: {flow}')
    gourmet = [e for e in events if e['ev'] == 'GOURMET_ASSIGNED']
    print(f"  Gourmet Cook assigned {len(gourmet)} time(s) (expected 1 per camp): seats {[e['seat'] for e in gourmet]}")

    selected = [e for e in events if e['ev'] == 'RECIPE_SELECTED']
    print(f'\nrecipe selection ({len(selected)} decisions):')
    by_seat = collections.defaultdict(collections.Counter)
    for e in selected:
        by_seat[e['seat']][(e.get('dish'), e.get('cookware'), 'special' if e.get('special') else 'common')] += 1
    for seat, counts in sorted(by_seat.items()):
        print(f'  seat {seat} ({profiles.get(seat, ("?",))[0]}):')
        for (dish, cookware, kind), n in counts.most_common():
            print(f'    {dish} [{cookware}, {kind}] x{n}')
    reasons = collections.Counter(e.get('reason') for e in selected)
    for reason, n in reasons.most_common(6):
        print(f'  reason: {reason} x{n}')
    evaluated = [e for e in events if e['ev'] == 'RECIPE_EVALUATED' and e.get('candidates')]
    if evaluated:
        tops = collections.Counter((c[0]['name'], c[0]['dish']) for c in (e['candidates'] for e in evaluated))
        print('  top-ranked recipe per evaluation:', ', '.join(f'{n} / {d} x{c}' for (n, d), c in tops.most_common(8)))
        gaps = [e['candidates'][0]['score'] - e['candidates'][1]['score'] for e in evaluated if len(e['candidates']) > 1]
        print(f'  score gap between the first and second candidate: {summarize([g * 10 for g in gaps])} (tenths)')
    special = sum(1 for e in selected if e.get('special'))
    print(f'  special ingredients {special}, common {len(selected) - special}')

    print('\ningredient availability:')
    missing = collections.Counter((e.get('name'), e.get('availability')) for e in events if e['ev'] == 'RARE_INGREDIENT_UNAVAILABLE')
    for (name, state), n in missing.most_common():
        print(f'  {name}: {state} (reported {n}x)')
    fallbacks = [e for e in events if e['ev'] == 'RECIPE_FALLBACK']
    print(f'  fallbacks {len(fallbacks)} of {len(selected)} selections ({100 * len(fallbacks) / max(1, len(selected)):.0f}%)')
    for (preferred, state, chosen), n in collections.Counter((e.get('preferred'), e.get('preferred_state'), e.get('selected')) for e in fallbacks).most_common(6):
        print(f'    {preferred} {state} -> {chosen} x{n}')

    cookware = collections.Counter((profiles.get(e['seat'], ('?',))[0], e.get('cookware')) for e in selected)
    print('\ncookware choices (profile, cookware):', dict(sorted(cookware.items(), key=str)))

    print('\nseasonings:')
    accepted = [e for e in events if e['ev'] == 'SEASONING_ACCEPTED']
    print(f"  accepted {collections.Counter(e.get('seasoning') for e in accepted)} new distinct {sum(1 for e in accepted if e.get('new_type'))} duplicates {sum(1 for e in accepted if not e.get('new_type'))}")
    plans = [e for e in events if e['ev'] == 'SEASONING_PLAN']
    if plans:
        print(f"  planned per dish {summarize([e['seasonings_wanted'] * 100 for e in plans])} (hundredths) expected quality mean {statistics.mean(e['expected_quality'] for e in plans):.2f}")
    lifts = collections.Counter(e.get('evidence') for e in events if e['ev'] == 'DISH_STATE' and e.get('to') == 'READY_FOR_REMOVAL')
    print('  dishes ready for removal at:', dict(lifts))
    for e in (e for e in events if e['ev'] in ('REMOVAL_LEVEL_FALLBACK',)):
        print(f"  removal level fallback: {e.get('result')}")

    estimates = [e for e in events if e['ev'] == 'BONUS_ESTIMATE']
    observed = [e for e in events if e['ev'] == 'BONUS_OBSERVED']
    print('\nbonuses (percent):')
    print(f"  estimated at serving {dict(zip(BONUS_NAMES, bonus_total(estimates, 'bonus_percent')))} over {len(estimates)} dishes")
    print(f"  derived after the third bite {dict(zip(BONUS_NAMES, bonus_total(observed, 'bonus_percent')))} over {len(observed)} dishes")
    estimated_quality = [e['quality'] for e in estimates]
    native_quality = [e['native_quality'] for e in observed if e.get('quality_observed')]
    if estimated_quality and native_quality:
        print(f'  quality estimated mean {statistics.mean(estimated_quality):.2f} vs native stored mean {statistics.mean(native_quality):.2f}')
    recipients = collections.Counter(e['recipient_seat'] for e in estimates)
    print(f'  dishes served per recipient seat: {dict(sorted(recipients.items()))}')

    reports = [e for e in events if e['ev'] == 'SEAT_REPORT' and e.get('recipes')]
    if reports:
        print('\nrecipe completion (per companion):')
        for e in reports:
            r = e['recipes']
            per_time = sum(max(0, v) for v in r['estimated_bonus_percent']) / r['prep_seconds'] if r.get('prep_seconds') else 0
            print(f"  seat {e['seat']} {r['profile']}: selected {r['selected']} prepared {r['prepared']} completed {r['completed']} failed {r['failed']} "
                  f"fallbacks {r['fallbacks']} common {r['common_ingredients']} special {r['special_ingredients']} pan {r['frying_pan']} pot {r['cooking_pot']} "
                  f"| bonus per prep second {per_time:.2f} | seasonings {r['seasonings_accepted']}")
            if 'top_ranked_selected' in r:
                print(f"    Gourmet: top-ranked completed {r['top_ranked_completed']} of {r['top_ranked_selected']}, missing rare {r['missing_rare_ingredients']}")


def recovery_report(events):
    """Targeting time, inaccessible objects, plate fairness, seasoning and removal quality, estimates and eating counts."""
    kinds = collections.Counter(e['ev'] for e in events)
    metrics = [e for e in events if e['ev'] == 'ACTION_METRICS']
    searched = sum(e.get('search_frames', 0) for e in metrics)
    wasted = sum(e.get('search_frames', 0) for e in metrics if e.get('result') == 'failed')
    print('\ntargeting and recovery:')
    print(f"  search frames {searched} ({searched / 60:.1f} s), wasted on failed actions {wasted} ({wasted / 60:.1f} s); "
          f"search started {kinds['TARGET_SEARCH_STARTED']} exhausted {kinds['TARGET_SEARCH_EXHAUSTED']} "
          f"marked inaccessible {kinds['TARGET_TEMPORARILY_INACCESSIBLE']} reselected {kinds['TARGET_RESELECTED']} "
          f"learned points distrusted {kinds['HOVER_POINT_DISTRUSTED']} excess travel {kinds['EXCESS_TRAVEL']}")
    for e in events:
        if e['ev'] == 'TARGET_TEMPORARILY_INACCESSIBLE':
            print(f"  f{e['f']} seat {e['seat']} unit {e.get('unit')} (item {e.get('item')}) strike {e.get('strikes')} unavailable {e.get('unavailable_frames')} frames: {e.get('reason')}")
    longest = sorted(((e.get('search_frames', 0), e['f'], e['seat'], e.get('action')) for e in metrics), reverse=True)[:3]
    for frames, frame, seat, action in longest:
        if frames:
            print(f'  longest searches: {frames} frames, seat {seat} {action} at f{frame}')

    served = collections.Counter()
    rankings = [e for e in events if e['ev'] == 'RECIPIENT_RANKING']
    for e in events:
        if e['ev'] == 'CONFIRM' and e.get('native_action') == 'SERVE_DISH':
            served[e.get('plate_owner')] += 1
    if served:
        total = sum(served.values())
        print('  meals served per plate: ' + ', '.join(f'seat {s}: {n} ({100 * n // total}%)' for s, n in sorted(served.items())))
    ineligible = collections.Counter()
    for e in rankings:
        for p in e.get('participants', []):
            if not p.get('eligible'):
                ineligible[(p['seat'], p.get('reason'))] += 1
    for (seat, reason), count in ineligible.most_common(8):
        print(f'  plate of seat {seat} ineligible: {reason} x{count}')
    print(f"  plate-busy replans {kinds['PLATE_BUSY_REPLAN']}, recipient rankings {len(rankings)}")

    eat_messages = collections.Counter(e['seat'] for e in events if e['ev'] == 'EAT_COMMAND_GENERATED')
    bites = collections.Counter(e['seat'] for e in events if e['ev'] == 'EAT_OBSERVED')
    meals = collections.Counter(e.get('recipient_seat') for e in events if e['ev'] == 'BONUS_OBSERVED')
    print(f"  eating per seat: native eat messages {dict(eat_messages)}, confirmed bites {dict(bites)}, completed meals {dict(meals)} "
          f"(the game repeats its own eat request every 16 frames; a bite follows every fourth)")

    gourmet = [e for e in events if e['ev'] == 'GOURMET_INITIAL_PRIORITY']
    for e in gourmet:
        print(f"  Gourmet first recipe: seat {e.get('gourmet_seat')} after {e.get('frames_before_first_recipe')} frames ({e.get('released_by')})")

    print(f"\nseasoning and removal: skipped for quality {kinds['SEASONING_SKIPPED_FOR_QUALITY']} cancelled {kinds['SEASONING_CANCELLED']} "
          f"stir windows missed {kinds['STIR_WINDOW_MISSED']}")
    lifted = collections.Counter(e.get('level') for e in events if e['ev'] == 'OPTIMAL_REMOVAL_WINDOW' and e.get('phase') == 'lifted')
    refused = sum(1 for e in events if e['ev'] == 'OPTIMAL_REMOVAL_WINDOW' and e.get('phase') == 'lift_refused')
    print(f"  dishes lifted at level: {dict(sorted(lifted.items()))}, refused lifts {refused}")
    for e in events:
        if e['ev'] == 'STIR_WINDOW_MISSED':
            print(f"  f{e['f']} seat {e['seat']} level {e.get('level')} window open {e.get('window_open_frames')} frames while {e.get('doing')} ({e.get('distance_to_station')} from the station)")

    completions = [e for e in events if e['ev'] == 'ACTUAL_COMPLETION']
    if completions:
        print('\nestimated versus actual (frames):')
        for e in completions:
            print(f"  seat {e['seat']} {e.get('dish')}: ready best {e.get('ready_best_frames')} expected {e.get('ready_expected_frames')} "
                  f"conservative {e.get('ready_conservative_frames')} | level 3 after {e.get('level3_reached_after_frames')} "
                  f"({e.get('stirs')} stirs) | total estimated {e.get('estimated_total_frames')} actual {e.get('actual_total_frames')} "
                  f"| quality expected {e.get('expected_quality')} actual {e.get('actual_quality')} (lifted at level {e.get('level_lifted')})")
    for e in events:
        if e['ev'] == 'SESSION_STATE_RESET':
            print(f"\nsession reset: hover points kept {e.get('hover_points_kept')}, initial plate bites {e.get('initial_plate_bites')}")
    replans = [e for e in events if e['ev'] == 'RECIPE_REPLANNED']
    for e in replans:
        print(f"  replan seat {e['seat']}: {e.get('previous_dish')} -> {e.get('dish')} ({e.get('cause')})")


def main(path, recipes_only=False, recovery_only=False):
    events = list(load(path))
    if not events:
        print('empty capture')
        return 1
    start = events[0]
    print(f"capture version {start.get('version')} session {start.get('session')} camp {start.get('camp')} "
          f"mode {start.get('mode')} seed {start.get('seed', '-')} events {len(events)}")

    if recipes_only:
        recipe_report(events)
        return 0
    if recovery_only:
        recovery_report(events)
        return 0
    kinds = collections.Counter(e['ev'] for e in events)
    print('\nevents:', ', '.join(f'{k} {v}' for k, v in kinds.most_common()))

    participants = {}
    for e in events:
        if e['ev'] == 'PARTICIPANT':
            participants[e['participant_seat']] = (e['kind'], e['class'], e.get('profile', -1))
        elif e['ev'] == 'FLOW_ASSIGNED':
            participants.setdefault(e['seat'], ('CPU', e.get('class', '?'), e.get('profile')))
    if participants:
        print('\nparticipants:')
        for seat, (kind, klass, profile) in sorted(participants.items()):
            print(f'  seat {seat}: {kind} {klass} profile {profile}')

    actions = collections.Counter()
    for e in events:
        if e['ev'] == 'ACTION_OBSERVED':
            actor = e.get('actor_seat', e.get('seat', -1))
            actions[(actor, e['action'], e.get('attribution_source', e.get('attribution', '?')))] += 1
    if actions:
        print('\nobserved actions (actor, action, attribution):')
        for (actor, action, how), count in sorted(actions.items(), key=lambda kv: (kv[0][0], kv[0][1])):
            print(f'  seat {actor:>2} {action:<36} {how:<12} {count}')

    # Human: confirm release to the next native message from the same seat; AI: release request to the result.
    human_delays, ai_delays = [], collections.defaultdict(list)
    pending_human, pending_ai = {}, {}
    for e in events:
        seat = e.get('seat', -1)
        if e['ev'] == 'BUTTON_UP' and e.get('actor_kind', 'human') == 'human':
            pending_human[seat] = e['f']
        elif e['ev'] == 'NATIVE_MESSAGE' and e.get('class') == 'CAMPCMD' and e.get('sender_seat') == seat and seat in pending_human:
            human_delays.append(e['f'] - pending_human.pop(seat))
        elif e['ev'] == 'BUTTON_RELEASE_REQUESTED':
            pending_ai[seat] = e['f']
        elif e['ev'] == 'NATIVE_ACTION_RESULT' and seat in pending_ai:
            ai_delays[e.get('action', '?')].append(e['f'] - pending_ai.pop(seat))
    if human_delays:
        print(f'\nhuman release -> CAMPCMD: {len(human_delays)} samples, min {min(human_delays)} max {max(human_delays)} frames')
    for action, delays in sorted(ai_delays.items()):
        print(f'AI release -> confirmation {action}: {len(delays)} samples, min {min(delays)} max {max(delays)} frames')

    reports = [e for e in events if e['ev'] == 'SEAT_REPORT']
    if reports:
        print('\nflow performance:')
        for r in reports:
            print(f"  seat {r['seat']} flow {r.get('profile')} {r.get('flow')}: cycles {r.get('cycles_completed')}/{r.get('cycles_started')} "
                  f"picked {r.get('picked')} placed {r.get('placed')} seasoning {r.get('seasonings_accepted')}/{r.get('seasonings_attempted')} "
                  f"stirs {r.get('stirs_accepted')}/{r.get('stirs_attempted')} removed {r.get('removed')} served {r.get('served')} "
                  f"recipients {r.get('recipients')} failed {r.get('failed')} idle {r.get('idle_seconds')}s | unfinished: {r.get('unfinished')}")

    failures = collections.Counter((e.get('seat'), e.get('action'), e.get('reason')) for e in events if e['ev'] == 'FAIL')
    if failures:
        print('\nfailures (seat, action, reason):')
        for (seat, action, reason), count in failures.most_common(30):
            print(f'  seat {seat} {action}: {reason} x{count}')
    recoveries = collections.Counter((e.get('seat'), e.get('strategy')) for e in events if e['ev'] == 'RECOVER')
    for (seat, strategy), count in recoveries.most_common(20):
        print(f'  recovery seat {seat} {strategy} x{count}')

    mismatches = collections.Counter()
    for e in events:
        if e['ev'] == 'HOVER_ACTUAL' and e.get('actual_unit') != e.get('expected_unit') and e.get('actual_unit', -1) >= 0:
            mismatches[(e['seat'], e['expected_unit'], e['actual_unit'])] += 1
    if mismatches:
        print('\nhover mismatches (seat, expected, actual):')
        for (seat, expected, actual), count in mismatches.most_common(20):
            print(f'  seat {seat} expected {expected} got {actual} x{count}')
    rejected = collections.Counter((e.get('seat'), e.get('reason')) for e in events if e['ev'] == 'TARGET_REJECTED')
    for (seat, reason), count in rejected.most_common(20):
        print(f'  target rejected seat {seat}: {reason} x{count}')

    transitions = collections.Counter()
    for e in events:
        if e['ev'] == 'OBJECT_STATE_CHANGED' and 'state' in e['changes']:
            before, after = e['changes']['state']
            transitions[(e['group'], before, after)] += 1
    if transitions:
        print('\nnative state transitions (group: before -> after):')
        for (group, before, after), count in sorted(transitions.items()):
            print(f'  {group}: {before} -> {after} x{count}')

    station_report(events)
    metrics_report(events)
    recipe_report(events)
    recovery_report(events)

    end = events[-1]
    if end['ev'] == 'CAPTURE_END':
        print(f"\nend: {end.get('reason')} frames {end.get('frames')} dropped {end.get('dropped')} write failures {end.get('write_failures')} "
              f"bytes {end.get('bytes', '-')}")
    return 0


def compare(paths):
    print('\ncomparison:')
    print(f"{'file':<48} {'camp':<5} {'seed':<12} {'gourmet':<8} {'sel':>4} {'spec':>4} {'fall':>4} {'done':>4}  estimated HP/ATK/DEF/SCORE | derived")
    for path in paths:
        events = list(load(path))
        if not events:
            continue
        r = recipe_summary(events)
        print(f"{path.split(chr(92))[-1].split('/')[-1]:<48} {str(r['camp']):<5} {str(r['seed']):<12} {str(r['gourmet']):<8} {r['selected']:>4} {r['special']:>4} "
              f"{r['fallbacks']:>4} {r['completed']:>4}  {r['estimated']} | {r['observed']}")


if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    flags = {a for a in sys.argv[1:] if a.startswith('--')}
    if not args or flags - {'--recipes', '--recovery'}:
        print(__doc__)
        sys.exit(2)
    code = 0
    for each in args:
        print(f'=== {each}')
        code = main(each, '--recipes' in flags, '--recovery' in flags) or code
    if len(args) > 1:
        compare(args)
    sys.exit(code)

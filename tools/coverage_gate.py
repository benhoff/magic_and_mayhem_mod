"""Deterministic coverage deltas and hash-bound change accounting (stdlib only)."""
import hashlib
import copy
from collections import deque
from functools import cache
import importlib.util
import json
from pathlib import Path
import re

_HEX64_MATCH = re.compile(r'^[0-9a-f]{64}$').match

from coverage_audit import audit
from coverage_reviews import load_journal, preserve_storage, storage
from coverage_evidence import Reader, evidence_digest, read_json
import path_aliases

spec = importlib.util.spec_from_file_location('gate_source_index', Path(__file__).with_name('index-coverage-sources.py'))
source_index = importlib.util.module_from_spec(spec)
spec.loader.exec_module(source_index)

REGISTER = 'research/runtime/coverage/register.json'
BASELINE = 'research/runtime/coverage/gate-baseline.json'
REVIEWS = 'research/runtime/coverage/change-reviews.json'
SCHEMA = 1
# Changes to enforcement/instructions also need accounting. Ordinary prose is
# linked through behavior documents; these files control the workflow itself.
CONTROL_FILES = ('AGENTS.md', 'docs/architecture.md', '.github/workflows/re-coverage.yml',
                 '.githooks/pre-commit', '.githooks/pre-push', '.githooks/reference-transaction', '.gitattributes',
                 '.evidence-store.json', '.evidence-commits.json', 'research/runtime/coverage/README.md',
                 'tools/evidence-lifecycle.json', 'research/runtime/coverage/evidence-retirements.json',
                 'research/runtime/coverage/path-aliases.json')
DRIFT = {'new_sources_without_index', 'removed_indexed_sources', 'changed_indexed_sources',
         'changed_focused_registers'}


def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(',', ':'), ensure_ascii=True).encode()


def digest(value):
    return hashlib.sha256(canonical(value)).hexdigest()


def file_digest(path):
    return evidence_digest(path)


def load_json(root, path):
    target = (root / path).resolve()
    if Path(path).is_absolute() or not target.is_relative_to(root.resolve()):
        raise ValueError(f'Escaping repository path: {path}')
    data = read_json(target, root=root)
    if path == REGISTER and 'register_shards' in data:
        from coverage_evidence import read_bytes
        from coverage_register import assemble_register
        return assemble_register(data, lambda rel: read_bytes((root / rel).resolve(), root=root))
    return data


def gap_items(report, *, stale_cache=None):
    """Stable identities, with staleness tracked per evidence/source pair."""
    result = {}
    for kind, items in sorted(report['findings'].items()):
        if kind in DRIFT or kind == 'source_applicability':
            continue
        if kind in {'validation_gaps', 'retired_execution_claims'} and not report.get('claim_bindings_required'):
            continue  # Historical trees retain their pre-adoption accounting contract.
        if kind == 'stale_evidence':
            path_json = {}
            sha256 = hashlib.sha256
            dumps = json.dumps
            for item in items:
                eid = item['id']
                head = '{"id":' + dumps(eid, ensure_ascii=True) + ',"source":'
                for p in item['changed_sources']:
                    if stale_cache is not None:
                        cached = stale_cache.get((eid, p))
                        if cached is not None:
                            result[cached[0]] = cached[1]
                            continue
                    pj = path_json.get(p)
                    if pj is None:
                        pj = dumps(p, ensure_ascii=True)
                        path_json[p] = pj
                    key = 'stale_evidence:' + sha256((head + pj + '}').encode('ascii')).hexdigest()
                    entry = {'kind': 'stale_evidence', 'identity': {'id': eid, 'source': p}}
                    result[key] = entry
                    if stale_cache is not None:
                        stale_cache[(eid, p)] = (key, entry)
            continue
        for item in items:
            # Discovery names are descriptive metadata, not identity.
            if kind in {'unclassified_functions', 'unmapped_callback_candidates'}:
                identity = {k: item[k] for k in ('build', 'entry')}
            else:
                identity = item
            key = kind + ':' + digest(identity)
            result[key] = {'kind': kind, 'identity': identity}
    return result


def snapshot(root, register=None):
    from verification_budget import workers
    with workers(root, snapshot=True), Reader(root, memoize=True) as reader:
        return _snapshot(root, register, reader)


def _snapshot(root, register, reader):
    root = Path(root).resolve()
    register = register if register is not None else load_json(root, REGISTER)
    recorded_sources = {}
    report = audit(root, register, recorded_sources=recorded_sources, reader=reader)
    if report['errors']:
        raise ValueError('Coverage audit failed: ' + '; '.join(report['errors']))
    if 'code_index' not in register:
        raise ValueError('Coverage gate requires a pinned code_index')
    drift = {k: report['findings'].get(k, []) for k in DRIFT if report['findings'].get(k)}
    if drift:
        raise ValueError('Reconcile source/focused-register drift before checking: ' + json.dumps(drift, sort_keys=True))
    for path in source_index.source_paths(root):
        resolved = (root/path).resolve()
        if not resolved.is_relative_to(root) or resolved.relative_to(root).parts[0] in {'original', 'working'}:
            raise ValueError(f'Unsafe source-census target: {path}')
    journal, review_paths = load_journal(root) if (root/REVIEWS).is_file() else ({'reviews': []}, {REVIEWS})
    # Discard the cache after this snapshot. Staged, Git-base and later working
    # snapshots must independently fingerprint their actual bytes.
    fingerprint = cache(reader.digest)
    sources = {item['path']: item for item in source_index.index(root, register)['files']}
    documents = [p for name in ('research', 'docs') for p in sorted((root/name).rglob('*'))
                 if p.is_file() and (p.suffix in {'.md', '.json'} or p.name == 'evidence.manifest')
                 and p.relative_to(root).as_posix() not in {BASELINE} | review_paths]
    # The audit already verified registered inputs. Freshly verify the remaining
    # immutable report payloads concurrently, with a bounded chunk per worker.
    reader.prefetch_digests(documents)
    for path in documents:
        relative = path.relative_to(root).as_posix()
        sources[relative] = {'path': relative, 'sha256': fingerprint(path), 'role': 'research', 'references': []}
    for path in CONTROL_FILES:
        if (root/path).is_file():
            sources[path] = {'path': path, 'sha256': fingerprint(root/path), 'role': 'control', 'references': []}
    for behavior in register['behaviors']:
        for path in behavior['documents']:
            if path not in sources:
                sources[path] = {'path': path, 'sha256': fingerprint(root/path), 'role': 'research', 'references': []}
            sources[path]['references'].append({'behavior': behavior['id'], 'role': 'documents'})
    evidence = {e['id']: e for e in register['evidence']}
    evidence_sources = {}
    evidence_keys = {}
    for eid, ev in sorted(evidence.items()):
        recorded = recorded_sources[eid]
        bindings = ev.get('source_bindings', {p: p for p in recorded})
        inputs = set(ev.get('recorded_inputs', []))
        evidence_keys[eid] = sorted(set(bindings) | inputs)
        evidence_sources[eid] = {p: recorded[key] for key, p in bindings.items() if key not in inputs}
    behaviors = {}
    builds = {b['id']: b for b in register['builds']}
    for behavior in register['behaviors']:
        bid = behavior['id']
        contract = {'behavior': behavior,
                    'sources': {p: fingerprint(root/(path_aliases.resolve(root, p) or p)) for role in ('implementation', 'tests', 'documents', 'validation_dependencies')
                                for p in behavior.get(role, [])},
                    'builds': [builds[k] for k in sorted({ref['build'] for ref in behavior['original']})],
                    'evidence': sorted((evidence[e] for e in behavior['evidence']), key=lambda e: e['id']),
                    'scenarios': sorted((s for s in register['scenarios'] if bid in s['behaviors']), key=lambda s: s['id'])}
        behaviors[bid] = {'sha256': digest(contract), 'record': behavior}
    return {'schema': SCHEMA, 'evidence_applicability': register.get('evidence_applicability', []), 'scope': 'Reviewed accounting baseline; gaps remain unresolved and evidence remains historical.',
            'sources': sources, 'behaviors': behaviors, 'evidence': evidence,
            'evidence_keys': evidence_keys, 'evidence_sources': evidence_sources,
            'evidence_id_imports': register.get('evidence_id_imports', []),
            'inventories': {b['inventory']: b['inventory_sha256'] for b in register['builds']},
            'research_artifacts': {p.relative_to(root).as_posix(): fingerprint(p)
                                   for p in sorted((root/'research').rglob('*.json'))
                                   if p.relative_to(root).as_posix() not in {BASELINE} | review_paths},
            'builds': {b['id']: b['source_sha256'] for b in register['builds']},
            'historical_reviews': journal['reviews'],
            'review_storage': storage(journal),
            'claim_bindings_required': register.get('claim_bindings_required', False),
            'gaps': gap_items(report)}, report


def validate_baseline(value):
    if value['schema'] != SCHEMA:
        raise ValueError('Unsupported gate baseline schema')
    for key in ('sources', 'behaviors', 'evidence', 'evidence_keys', 'evidence_sources', 'builds', 'gaps', 'inventories', 'research_artifacts'):
        if not isinstance(value[key], dict):
            raise ValueError(f'Invalid baseline {key}')
    for path, item in value['sources'].items():
        if Path(path).is_absolute() or '..' in Path(path).parts or item['path'] != path:
            raise ValueError(f'Invalid baseline source path: {path}')
    if not isinstance(value['historical_reviews'], list):
        raise ValueError('Invalid baseline review history')


def changes(before, after):
    files = []
    affected = set()
    for path in sorted(set(before['sources']) | set(after['sources'])):
        old, new = before['sources'].get(path), after['sources'].get(path)
        if old != new:
            references = sorted({ref['behavior'] for item in (old, new) if item
                                 for ref in item['references']})
            affected.update(references)
            files.append({'path': path, 'before_sha256': old['sha256'] if old else None,
                          'after_sha256': new['sha256'] if new else None, 'behaviors': references,
                          'role': (new or old)['role'],
                          'change': 'added' if old is None else 'removed' if new is None else
                                    'modified' if old['sha256'] != new['sha256'] else 'links_changed'})
            if 'git_mode' in (old or {}) or 'git_mode' in (new or {}):
                files[-1].update(before_mode=old.get('git_mode') if old else None,
                                 after_mode=new.get('git_mode') if new else None)
    for bid in sorted(set(before['behaviors']) | set(after['behaviors'])):
        if before['behaviors'].get(bid) != after['behaviors'].get(bid):
            affected.add(bid)
    contracts = [{'id': bid,
                  'before_sha256': before['behaviors'][bid]['sha256'] if bid in before['behaviors'] else None,
                  'after_sha256': after['behaviors'][bid]['sha256'] if bid in after['behaviors'] else None}
                 for bid in sorted(affected)]
    gaps = {key: after['gaps'][key] for key in sorted(set(after['gaps']) - set(before['gaps']))}
    return {'files': files, 'behaviors': contracts, 'new_gaps': gaps}


def immutable_errors(before, after, merge_history=None):
    errors = []
    if before.get('claim_bindings_required') and not after.get('claim_bindings_required'):
        errors.append('Execution-claim policy cannot be disabled after adoption')
    for path, sha in before['inventories'].items():
        if after['research_artifacts'].get(path) != sha:
            errors.append(f'Pinned original inventory removed or overwritten: {path}; retain it and export a new snapshot')
    for build, sha in before['builds'].items():
        if after['builds'].get(build) != sha:
            errors.append(f'Original build removed or rebound: {build}')
    current_applicability = {r['id']: r for r in after.get('evidence_applicability', [])}
    for ref in before.get('evidence_applicability', []):
        if current_applicability.get(ref['id']) != ref:
            errors.append('Historical source-applicability review removed or rewritten: ' + ref['id'])
    imports=(merge_history or {}).get('evidence_id_imports', [])
    for item in before.get('evidence_id_imports', []):
        if item not in after.get('evidence_id_imports', []):
            errors.append('Historical evidence-ID import removed or rewritten')
    for eid, old in before['evidence'].items():
        target=eid
        new = after['evidence'].get(eid)
        # Only actual independent merge parents can attest an ID collision.
        # The imported row must be identical, including provenance, except ID.
        if old != new:
            matches=[x for x in imports if x['historical_id']==eid and x['historical_record']==old]
            if len(matches)==1:
                target=matches[0]['imported_id'];candidate=after['evidence'].get(target)
                if candidate==dict(old,id=target):new=candidate;old=dict(old,id=target)
        if new is None:
            errors.append(f'Historical evidence removed: {eid}')
            continue
        # A rename may rebind the same recorded keys. Report identity, assertions
        # and recorded hashes must stay immutable; new results require new IDs.
        fixed = lambda e: {k: v for k, v in e.items() if k not in {'source_bindings', 'scope', 'recorded_inputs'}}
        if fixed(old) != fixed(new):
            errors.append(f'Historical evidence rewritten: {eid}; register a new evidence ID')
        if not set(before['evidence_keys'][eid]) <= set(after['evidence_keys'].get(target, [])):
            errors.append(f'Historical provenance keys removed: {eid}')
        for key in new.get('recorded_inputs', []):
            target = old.get('source_bindings', {}).get(key, key)
            if Path(target).suffix in source_index.SUFFIXES or Path(target).name == 'CMakeLists.txt':
                errors.append(f'Historical code provenance reclassified as input: {eid}/{key}')
    return errors


VALIDATION_STAGES = ('implementation', 'comparison', 'integration', 'replacement')


def review_stages(review, behavior):
    """Explicit stage credit never renews an undeclared historical milestone."""
    selected = review.get('validation', {}).get('stages')
    if selected is not None:
        return selected
    return ['implementation'] + [stage for stage in VALIDATION_STAGES[1:]
                                 if behavior['status'][stage] != 'none']


def review_errors(review, delta, before, after, audit_report, historical=False,
                  *, current_files=None, current_behaviors=None, shape_cache=None):
    errors = []
    label = review.get('id', '(missing ID)')
    if shape_cache is not None and id(review) in shape_cache:
        shape_errors, early_stop = shape_cache[id(review)]
        errors.extend(shape_errors)
        if early_stop:
            return errors, [], []
        validation = review.get('validation', {})
        status = validation.get('status')
    else:
        early_stop = False
        if not isinstance(label, str) or not label.strip():
            errors.append('Review ID missing')
        if not isinstance(review.get('reason'), str) or not review['reason'].strip():
            errors.append(f'{label}: review reason missing')
        validation = review.get('validation', {})
        status = validation.get('status')
        if status not in {'pending', 'recorded', 'not_required'} or not isinstance(validation.get('reason'), str) or not validation['reason'].strip():
            errors.append(f'{label}: explicit validation status/reason required')
        selected = validation.get('stages')
        # A pending empty list explicitly asserts no validation dimensions.
        # Preserve such immutable custody receipts without granting stage credit.
        if selected is not None and not (status == 'pending' and selected == []) and (status != 'recorded' or not isinstance(selected, list)
                                    or not selected or any(stage not in VALIDATION_STAGES for stage in selected)
                                    or len(set(selected)) != len(selected)):
            errors.append(f'{label}: stages requires a nonempty unique list of recorded validation dimensions')
            early_stop = True
        if not early_stop:
            for field, key in (('files', 'path'), ('behaviors', 'id')):
                seen = set()
                for item in review.get(field, []):
                    name = item[key]
                    if name in seen:
                        errors.append(f'{label}: duplicate {field} entry {name}')
                    seen.add(name)
                    for prop in ('before_sha256', 'after_sha256'):
                        value = item[prop]
                        if value is not None and (not isinstance(value, str) or not _HEX64_MATCH(value)):
                            errors.append(f'{label}: malformed {prop} for {name}')
        if shape_cache is not None:
            shape_cache[id(review)] = (tuple(errors), early_stop)
        if early_stop:
            return errors, [], []
    # Exact receipts imported from a verified merge parent stay historical.
    # Check their shape, but grant no final-file, behavior, gap or validation credit.
    if historical:
        return errors, [], []
    if current_files is None:
        current_files = {f['path']: f for f in delta['files']}
    if current_behaviors is None:
        current_behaviors = {b['id']: b for b in delta['behaviors']}
    if not current_files and not current_behaviors:
        return errors, [], []
    matched_files = [current_files[f['path']] for f in review.get('files', [])
                     if f['path'] in current_files and all(f.get(k) == current_files[f['path']][k] for k in ('before_sha256', 'after_sha256','before_mode','after_mode') if k in current_files[f['path']])]
    matched_behaviors = [b['id'] for b in review.get('behaviors', [])
                         if b['id'] in current_behaviors and b == current_behaviors[b['id']]]
    # A recorded execution receipt is bound to its behavior contracts. When
    # every named contract has moved on, unchanged files from that old receipt
    # must not reactivate its now-historical evidence against a later version.
    # Leave the receipt intact, but give it no coverage credit in this delta;
    # current files/contracts still need a matching new receipt and validation.
    if status == 'recorded' and review.get('behaviors') and not matched_behaviors:
        return errors, [], []
    if status == 'not_required':
        if any(f['role'] not in {'tool', 'test', 'build', 'control', 'research'} for f in matched_files):
            errors.append(f'{label}: engine/protocol code requires pending or recorded validation')
        for bid in matched_behaviors:
            b = after['behaviors'].get(bid, before['behaviors'].get(bid))['record']
            if b['kind'] == 'recovered' or any(b['status'][k] != 'none' for k in ('comparison', 'integration', 'replacement')):
                errors.append(f'{label}: {bid} has recovered/validated behavior; validation cannot be not_required')
    if status == 'recorded' and (matched_files or matched_behaviors):
        ids = validation.get('evidence', [])
        stale = {item['id'] for item in audit_report['findings']['stale_evidence']}
        stale.update(audit_report['findings'].get('retired_evidence', []))
        stale.update(audit_report['findings'].get('unavailable_evidence', []))
        fresh = []
        for eid in ids:
            ev = after['evidence'].get(eid)
            if (not ev or ev['kind'] == 'static' or eid in stale
                    or ('checked_evidence'in audit_report and eid not in audit_report['checked_evidence'])):
                errors.append(f'{label}: validation evidence missing, static or stale: {eid}')
            else:
                fresh.append(eid)
        if not fresh:
            errors.append(f'{label}: recorded validation needs fresh execution evidence')
        for bid in matched_behaviors:
            b = after['behaviors'].get(bid, {}).get('record')
            if b and not set(b['evidence']) & set(fresh):
                errors.append(f'{label}: fresh validation does not link affected behavior {bid}')
            if b:
                stages = review_stages(review, b)
                if any(b['status'][stage] == 'none' for stage in stages):
                    errors.append(f'{label}: selected validation stage has no declared milestone for {bid}')
                linked = {after['evidence'][eid]['kind'] for eid in fresh if eid in b['evidence']}
                required = []
                if 'comparison' in stages and b['status']['comparison'] == 'recorded':
                    required.append({'isolated_original', 'live_equivalence', 'live_replacement'})
                level = b['status']['integration']
                if 'integration' in stages and level in {'headless', 'preview'}:
                    required.append({'native_integration'})
                elif 'integration' in stages and level in {'live_observation', 'live_equivalence'}:
                    required.append({level} | ({'live_replacement'} if level == 'live_equivalence' else set()))
                if 'replacement' in stages and b['status']['replacement'] != 'none':
                    required.append({'live_replacement'})
                if any(not kinds & linked for kinds in required):
                    errors.append(f'{label}: fresh evidence kind does not support current validation levels for {bid}')
                support = next((row['current_validation'] for row in audit_report.get('behaviors', [])
                                if row['id'] == bid), {})
                for stage in stages if after.get('claim_bindings_required', True) else []:
                    if not set(support.get(stage, {}).get('evidence', [])) & set(fresh):
                        errors.append(f'{label}: {bid}/{stage} requires scope-bound execution evidence with complete sources and scenario links')
        for f in matched_files:
            if f['after_sha256'] and f['role'] not in {'control', 'research'} and not any(after['evidence_sources'][eid].get(f['path']) == f['after_sha256'] for eid in fresh):
                errors.append(f'{label}: fresh validation does not fingerprint changed source {f["path"]}')
    return errors, matched_files, matched_behaviors


def receipt_chains(delta, reviews, before, after, audit_report, *, shape_cache=None):
    """Compose exact receipt edges without claiming intermediate validation.

    Final receipts still undergo current-source evidence checks in check().
    This composes content/contract accounting only; it is not a Git history audit.
    """
    if not delta['files'] and not delta['behaviors']:
        return [(review, []) for review in reviews]
    empty_delta = {'files': [], 'behaviors': []}
    empty_map = {}
    valid = []
    for review in reviews:
        problems, _, _ = review_errors(review, empty_delta, before, after, audit_report,
                                       current_files=empty_map, current_behaviors=empty_map,
                                       shape_cache=shape_cache)
        validation = review.get('validation', {})
        recorded = validation.get('status') == 'recorded'
        evidence_ids = validation.get('evidence', [])
        historical_proof = bool(evidence_ids) and all(e in after['evidence'] and after['evidence'][e]['kind'] != 'static'
                                                     for e in evidence_ids)
        if not problems and (not recorded or historical_proof):
            valid.append(review)
    delta_files = {f['path']: f for f in delta['files']}
    delta_behaviors = {b['id']: b for b in delta['behaviors']}
    graphs = {}
    for field, key in (('files', 'path'), ('behaviors', 'id')):
        for review in valid:
            for item in review.get(field, []):
                if review['validation']['status'] == 'not_required':
                    if field == 'files':
                        change = delta_files.get(item[key])
                        if change and change['role'] not in {'tool', 'test', 'build', 'control', 'research'}:
                            continue
                    else:
                        b = after['behaviors'].get(item[key], before['behaviors'].get(item[key]))
                        if b and (b['record']['kind'] == 'recovered' or any(
                                b['record']['status'][s] != 'none' for s in ('comparison', 'integration', 'replacement'))):
                            continue
                graphs.setdefault((field, item[key]), {}).setdefault(item['before_sha256'], []).append(
                    (item['after_sha256'], review))

    def path(field, name, start, end):
        queue = deque([(start, [])])
        seen = {start}
        while queue:
            value, chain = queue.popleft()
            if value == end:
                return chain
            for target, review in graphs.get((field, name), {}).get(value, []):
                if target not in seen:
                    seen.add(target)
                    queue.append((target, chain + [review]))
        return None

    target_maps = {'files': delta_files, 'behaviors': delta_behaviors}
    adapted = []
    for review in reviews:
        rewrites = []
        for field, key in (('files', 'path'), ('behaviors', 'id')):
            targets = target_maps[field]
            for idx, item in enumerate(review.get(field, [])):
                target = targets.get(item[key])
                if not target or item['after_sha256'] != target['after_sha256']:
                    continue
                chain = path(field, item[key], target['before_sha256'], item['before_sha256'])
                if chain is not None:
                    rewrites.append((field, idx, target['before_sha256'], chain))
        if not rewrites:
            adapted.append((review, []))
            continue
        value = copy.deepcopy(review)
        prefixes = []
        for field, idx, before_sha, chain in rewrites:
            value[field][idx]['before_sha256'] = before_sha
            prefixes.extend(chain)
        adapted.append((value, prefixes))
    return adapted


def check(before, after, reviews, audit_report, merge_history=None):
    validate_baseline(before)
    delta = changes(before, after)
    errors = immutable_errors(before, after, merge_history)
    errors.extend((merge_history or {}).get('errors', []))
    try:
        preserve_storage(before.get('review_storage', {}), reviews)
    except ValueError as error:
        errors.append(str(error))
    covered_files, covered_behaviors, covered_gaps = set(), set(), set()
    validated_stages = {}
    if reviews.get('schema') != SCHEMA:
        raise ValueError('Unsupported change-review schema')
    merge_history = merge_history or {'statuses': {}, 'reviews': [], 'parents': []}
    historical_ids = set(merge_history['reviews'])
    current_reviews = {r['id']: r for r in reviews['reviews']}
    if 'frozen_sha256' in reviews:
        previous_ids = [r['id'] for r in before['historical_reviews']]
        accepted_ids = set(previous_ids)
        if [rid for rid in current_reviews if rid in accepted_ids] != previous_ids:
            errors.append('Accepted change-review order changed')
    for old in before['historical_reviews']:
        if current_reviews.get(old['id']) != old:
            errors.append(f'Historical change review removed or rewritten: {old["id"]}; append a new receipt')
    seen = set()
    shape_cache = {}
    current_files = {f['path']: f for f in delta['files']}
    current_behaviors = {b['id']: b for b in delta['behaviors']}
    composed = receipt_chains(delta, reviews['reviews'], before, after, audit_report, shape_cache=shape_cache)
    # A later exact pending review can re-account an immutable execution report
    # without claiming its old source closure is current. Artifact-only recorded
    # receipts have no behavior hashes to retire through the usual contract rule.
    # Grant the older receipt no file/behavior/gap/validation credit; current
    # changes still need the independently checked pending review below.
    pending_artifacts = set()
    if current_files:
        for position, (review, _) in enumerate(composed):
            if review.get('validation', {}).get('status') != 'pending':
                continue
            problems, files, _ = review_errors(review, delta, before, after, audit_report,
                                               current_files=current_files, current_behaviors=current_behaviors,
                                               shape_cache=shape_cache)
            if not problems:
                pending_artifacts.update((position, f['path'], f['before_sha256'], f['after_sha256'])
                                         for f in files if f['role'] == 'research')
    used_chains = {}
    for position, (review, prefixes) in enumerate(composed):
        rid = review['id']
        if rid in seen:
            errors.append(f'Duplicate change-review ID: {rid}')
        seen.add(rid)
        artifact_paths = {after['evidence'][eid]['record'] for eid in review.get('validation', {}).get('evidence', [])
                          if eid in after['evidence'] and after['evidence'][eid]['kind'] != 'static'}
        matches = [current_files[f['path']] for f in review.get('files', []) if f['path'] in current_files
                   and all(f.get(k) == current_files[f['path']][k] for k in ('before_sha256', 'after_sha256','before_mode','after_mode') if k in current_files[f['path']])]
        retired_artifacts = (review.get('validation', {}).get('status') == 'recorded'
                             and not review.get('behaviors') and bool(matches)
                             and all(f['role'] == 'research' and f['path'] in artifact_paths
                                     and any(later > position and (path, pre, post) ==
                                             (f['path'], f['before_sha256'], f['after_sha256'])
                                             for later, path, pre, post in pending_artifacts)
                                     for f in matches))
        problems, files, behaviors = review_errors(review, delta, before, after, audit_report,
                                                   historical=rid in historical_ids or retired_artifacts,
                                                   current_files=current_files, current_behaviors=current_behaviors,
                                                   shape_cache=shape_cache)
        errors.extend(problems)
        if problems:
            continue
        covered_files.update(f['path'] for f in files)
        covered_behaviors.update(behaviors)
        if review['validation']['status'] == 'recorded':
            for bid in behaviors:
                record = after['behaviors'][bid]['record']
                validated_stages.setdefault(bid, set()).update(review_stages(review, record))
        # Gap acknowledgements count only in a receipt matching this change.
        if files or behaviors:
            covered_gaps.update(review.get('pending_gaps', []))
            for prefix in prefixes:
                covered_gaps.update(prefix.get('pending_gaps', []))
            if prefixes:
                used_chains[rid] = sorted({p['id'] for p in prefixes})
    for f in delta['files']:
        if f['path'] not in covered_files:
            errors.append(f'Unreviewed source change: {f["path"]}')
    for b in delta['behaviors']:
        if b['id'] not in covered_behaviors:
            errors.append(f'Unreviewed behavior change: {b["id"]}')
        old = before['behaviors'].get(b['id'], {}).get('record', {}).get('status', {})
        new = after['behaviors'].get(b['id'], {}).get('record', {}).get('status', {})
        ranks = {'implementation': {'none': 0, 'partial': 1, 'scoped': 2},
                 'comparison': {'none': 0, 'recorded': 1},
                 'integration': {'none': 0, 'headless': 1, 'preview': 2, 'live_observation': 3, 'live_equivalence': 4},
                 'replacement': {'none': 0, 'scoped_live': 1}}
        promoted = {stage for stage in ranks
                    if ranks[stage].get(new.get(stage), 0) > ranks[stage].get(old.get(stage), 0)
                    and (stage != 'implementation' or new.get(stage) == 'scoped')}
        if (promoted - validated_stages.get(b['id'], set())
                and b['id'] not in merge_history['statuses']):
            errors.append(f'Status promotion requires fresh recorded validation: {b["id"]}')
    for key in delta['new_gaps']:
        if key not in covered_gaps:
            errors.append(f'New gap needs explicit pending accounting: {key}')
    # An unmatched changed file with existing unlinked debt still requires a
    # hash-bound receipt. No blanket acknowledgement exempts future edits.
    return {'schema': SCHEMA, 'scope': 'Change accounting; no whole-engine completeness claim',
            'baseline_sha256': digest(before), 'errors': sorted(set(errors)),
            'merge_history': merge_history,
            'warnings': audit_report['warnings'], 'changes': delta, 'receipt_chains': used_chains,
            'counts': {'changed_files': len(delta['files']), 'affected_behaviors': len(delta['behaviors']),
                       'new_gaps': len(delta['new_gaps']), 'existing_gaps': len(set(before['gaps']) & set(after['gaps']))}}


def draft(delta):
    return {'schema': SCHEMA, 'reviews': [{'id': 'change-' + digest(delta)[:16], 'reason': '',
            'files': [{k: f[k] for k in ('path', 'before_sha256', 'after_sha256','before_mode','after_mode')if k in f} for f in delta['files']],
            'behaviors': delta['behaviors'], 'pending_gaps': sorted(delta['new_gaps']),
            'validation': {'status': 'pending', 'reason': '', 'evidence': []}}]}

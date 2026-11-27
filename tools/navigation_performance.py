"""Strict bounded navigation timings; instrumentation is never a scale proof."""
import math
import statistics
import struct

LIMIT=32768
EVALUATOR_LIMIT=65536
HEADER=struct.Struct('<8s6I8I')
ROW=struct.Struct('<24I')
FOOTER=struct.Struct('<8s6I')

def distribution(values):
    if not values:return None
    ordered=sorted(values)
    return dict(samples=len(values),mean=statistics.fmean(values),median=statistics.median(values),
        p95=ordered[math.ceil(len(values)*.95)-1],p99=ordered[math.ceil(len(values)*.99)-1],maximum=ordered[-1])

def decode(data):
    if not HEADER.size+FOOTER.size<=len(data)<=HEADER.size+ROW.size*EVALUATOR_LIMIT+FOOTER.size:
        raise ValueError('Navigation performance size')
    magic,version,size,lo,hi,limit,flags,*reserved=HEADER.unpack_from(data)
    if magic!=b'MNMNPF01' or version not in (1,2,3,4,5,6,7,8,9,10,11,12,13) or size!=96 or limit!=(EVALUATOR_LIMIT if 10<=version<=12 else LIMIT) or (flags not in (0,1,3,4)if version==1 else flags not in (8,9,11)) or any(reserved):
        raise ValueError('Navigation performance identity')
    frequency=lo+(hi<<32)
    end,count,dropped,foreign,failed,owner,zero=FOOTER.unpack_from(data,len(data)-FOOTER.size)
    if end!=b'MNMNPEND' or not frequency or not owner or dropped or foreign or failed or zero or not 0<count<=limit or len(data)!=64+count*96+32:
        raise ValueError('Incomplete, overflowed or failed navigation performance trace')
    rows=list(ROW.iter_unpack(data[64:-32]));previous=0;cpu=None
    kind_limit = {1:6, 2:10, 3:12, 4:18, 5:25, 6:26, 7:43, 8:49, 9:53, 10:59, 11:59, 12:59, 13:78}[version]
    cpu_kinds = (3, 5, *range(6, kind_limit)) if version != 1 else (3, 5)
    for index,r in enumerate(rows,1):
        start=r[4]+(r[5]<<32);finish=r[6]+(r[7]<<32)
        if r[0]!=index or r[1] not in range(1,kind_limit) or version==13 and 12<=r[1]<59 or r[3]!=(0 if r[1]==4 else owner) or finish<start or finish<previous:
            raise ValueError('Navigation performance sequence/thread/clock')
        if r[13]>32 or r[14]>r[13] or r[19] not in range(257) and r[19]!=0xffffffff or (r[23] and r[1] not in ((36,37,42,53,54,55,56,57) if version==12 else (36,37,53,54,55,56,57) if version==11 else (36,37,53,54,55,56) if version==10 else (36,37) if 7<=version<=9 else ())) or r[21]&~(23 if version==1 else 63) or r[21]&(7 if version==1 else 15)!=flags:
            raise ValueError('Navigation performance counters/flags')
        if r[1] not in cpu_kinds and any(r[8:12]):raise ValueError('CPU timestamps require accepted-update boundary')
        if r[1] in cpu_kinds:
            stamp=r[8]+(r[9]<<32)+r[10]+(r[11]<<32)
            if cpu is not None and stamp<cpu:raise ValueError('Regressing engine-thread CPU clock')
            cpu=stamp
        previous=finish
    return dict(version=version,frequency=frequency,flags=flags,owner=owner,rows=rows)

def markers(trace):
    points=[r for r in trace['rows']if r[1]==5]
    if len(points)!=2 or any(not r[21]&16 for r in points):raise ValueError('Require two settled World measurement markers')
    a,b=points;ticks=(b[2]-a[2])%2**32
    sequence=(b[20]-a[20])%2**32
    if not 0<ticks<2**31 or not ticks<=sequence<2**31:raise ValueError('Measurement counter rollback/stall')
    if any(r[19]==0xffffffff for r in points):raise ValueError('Measurement population unavailable')
    elapsed=(b[4]+(b[5]<<32)-a[4]-(a[5]<<32))/trace['frequency']
    cpu=lambda r:r[8]+(r[9]<<32)+r[10]+(r[11]<<32)
    if elapsed<=0 or elapsed>600 or cpu(b)<=cpu(a):raise ValueError('Measurement wall/CPU clock invalid')
    return dict(clock_window=(a[22],b[22]),ticks=ticks,elapsed_seconds=elapsed,advancing_hz=ticks/elapsed,
        engine_thread_cpu_ms_per_update=(cpu(b)-cpu(a))/10000/ticks,minimum_endpoint_population=min(a[19],b[19]))

def summarize(trace,min_updates=100,warmup=20,cpu_window=20,clock_window=None):
    frequency=trace['frequency'];rows=trace['rows']
    if clock_window is not None:
        lo,hi=clock_window;span=(hi-lo)%2**32
        if span>600000:raise ValueError('Invalid process-clock window')
        rows=[r for r in rows if r[1]==4 or (r[22]-lo)%2**32<=span]
        if not rows:raise ValueError('Empty measurement window')
    if min_updates<1 or warmup<0 or cpu_window<1:raise ValueError('Invalid measurement window')
    points=[r for r in rows if r[1]==3];intervals=[];blocks=[];chain=[];all_pairs=[]
    for a,b in zip(points,points[1:]):
        if (a[21]&b[21]&16) and (b[2]-a[2])%2**32==1 and (b[20]-a[20])%2**32==1:
            all_pairs.append((a,b))
        else:all_pairs.append(None)
    skipped=0
    for pair in all_pairs:
        if pair is None:chain=[];continue
        if skipped<warmup:skipped+=1;continue
        a,b=pair;intervals.append((b[4]+(b[5]<<32)-a[4]-(a[5]<<32))*1000/frequency)
        chain.append(pair)
        if len(chain)==cpu_window:
            first,last=chain[0][0],chain[-1][1]
            cpu=lambda r:r[8]+(r[9]<<32)+r[10]+(r[11]<<32)
            blocks.append((cpu(last)-cpu(first))/10000/cpu_window);chain=[]
    accepted=[r for pair in all_pairs if pair for r in pair]
    low=accepted[min(warmup*2,len(accepted)-1)][4]+(accepted[min(warmup*2,len(accepted)-1)][5]<<32) if accepted else 0
    measured=[r for r in rows if r[21]&16 and r[4]+(r[5]<<32)>=low and r[1] in (1,2)]
    elapsed=lambda r:(r[6]+(r[7]<<32)-r[4]-(r[5]<<32))*1000/frequency
    pop=[r[19]for r in measured if r[19]!=0xffffffff]
    cpu_stamps=[r[8]+(r[9]<<32)+r[10]+(r[11]<<32)for r in points]
    cpu_steps=[b-a for a,b in zip(cpu_stamps,cpu_stamps[1:])if b>a]
    tick_rows=[r for r in measured if r[1]==1]
    tracked=sum(r[14]>0 for r in tick_rows)
    return dict(cpu_clock_advanced=bool(cpu_steps),minimum_observed_cpu_increment_ms=min(cpu_steps)/10000 if cpu_steps else None,sufficient_updates=len(intervals)>=min_updates,advancing_intervals=len(intervals),excluded_final_boundary=True,
        navigation_body_ms=distribution([elapsed(r)for r in measured if r[1]==1]),
        mouse_callback_ms=distribution([elapsed(r)for r in measured if r[1]==2]),
        timer_pair_ms=distribution([elapsed(r)for r in rows if r[1]==4]),
        accepted_interval_ms=distribution(intervals),engine_thread_cpu_ms_per_update_in_blocks=distribution(blocks),cpu_window_updates=cpu_window,
        minimum_population=min(pop)if pop else None,maximum_population=max(pop)if pop else None,
        tracked_tick_samples=tracked,tracked_tick_fraction=tracked/len(tick_rows)if tick_rows else 0,
        tracked_cohort_samples={str(n):sum(r[14]>=n for r in tick_rows)for n in range(2,33)},
        population_unavailable=any(r[19]==0xffffffff for r in measured),
        maximum_tracked=max((r[14]for r in measured),default=0),cohort_capacity=32,simultaneous_adapter_groups=1,
        provider_calls=dict(zip(('legality','occupancy','line','yield_appends'),rows[-1][15:19])),
        scope='Tick C-body timings exclude the outer CPU-preservation thunk; whole engine-thread CPU blocks include it and later original work, rendering/input and observer overhead. Thread CPU clock may be quantized; block averages are not individual-update p99 CPU times. Accepted wall intervals include pacing. Timer-pair samples do not establish total observer overhead. No congestion/arrival/large-population claim from timing alone.')

def compare(arms,population=16,group_size=2,groups=1,nav_p99_ms=1.0,cpu_delta_ms=1.0,interval_ratio=1.02,mouse_p99_ms=2.0,minimum_tracked_samples=100,minimum_tracked_fraction=.25):
    if not 1<=population<=256 or not 2<=group_size<=32 or not 1<=groups<=128:raise ValueError('Invalid requested workload')
    if set(arms)!= {'original','spread','yield'}:raise ValueError('Require all three explicit arms')
    failures=[];gaps=[];baseline=arms['original'];base_cpu=baseline['engine_thread_cpu_ms_per_update_in_blocks'];base_interval=baseline['accepted_interval_ms']
    for name,s in arms.items():
        if not s.get('cpu_clock_advanced',False):gaps.append(name+': CPU clock did not advance')
        if not s['sufficient_updates']:gaps.append(name+': insufficient advancing updates')
        if s.get('population_unavailable')or s['minimum_population'] is None or s['minimum_population']<population:gaps.append(name+': requested population not observed')
        if name!='original' and s['maximum_tracked']<group_size:gaps.append(name+': requested group size not observed')
        if name!='original' and (s['tracked_cohort_samples'][str(group_size)]<minimum_tracked_samples or s['tracked_tick_fraction']<minimum_tracked_fraction):gaps.append(name+': insufficient sustained navigation workload')
        if groups>s['simultaneous_adapter_groups']:gaps.append(name+': simultaneous group coverage unavailable')
        mouse=s['mouse_callback_ms']
        if not mouse or mouse['samples']<10:gaps.append(name+': insufficient mouse callbacks')
        elif mouse['p99']>mouse_p99_ms:failures.append(name+': mouse callback p99 budget')
        nav=s['navigation_body_ms'];cpu=s['engine_thread_cpu_ms_per_update_in_blocks'];interval=s['accepted_interval_ms']
        if not nav or not cpu or not interval:gaps.append(name+': missing timing domain');continue
        if nav['p99']>nav_p99_ms:failures.append(name+': navigation body p99 budget')
        if name!='original' and base_cpu and cpu['mean']-base_cpu['mean']>cpu_delta_ms:failures.append(name+': added engine-thread CPU budget')
        if name!='original' and base_interval and interval['mean']>base_interval['mean']*interval_ratio:failures.append(name+': accepted-update cadence budget')
    return dict(performance_pass=not failures and not gaps,failures=failures,coverage_gaps=gaps,
        requested=dict(population=population,group_size=group_size,groups=groups),
        budgets=dict(navigation_body_p99_ms=nav_p99_ms,added_mean_engine_thread_cpu_ms=cpu_delta_ms,mean_interval_ratio=interval_ratio,mouse_callback_p99_ms=mouse_p99_ms),
        gameplay_success_verified=False,scope='Performance budget only. Require independent matched input/source/host bindings and actual blocked-off/recovery-on gameplay witnesses before a scale-success claim.')

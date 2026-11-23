# Linux Kernel Research Notes — Performance Engineering Perspective

> Working notes for understanding the Linux kernel as a **resource manager and latency path**, not just as an OS textbook topic.  
> Goal: map kernel components → responsibilities → hardware interaction → measurable performance effects.

---

## 1. Why the Kernel Matters for Performance Engineering

From a PE view, the kernel is the layer that:

| Concern | What the kernel decides | What you measure |
|---------|-------------------------|------------------|
| CPU time | Who runs, for how long, on which core | `perf`, sched latency, CPU util, steal |
| Memory | Virtual→physical mapping, reclaim, NUMA | RSS/VSZ, page faults, reclaim, bandwidth |
| I/O | Block/network queues, interrupt vs poll | latency histograms, throughput, wait |
| Isolation | cgroups, namespaces, priorities | noisy neighbor, throttling |
| Observability | tracing, counters, eBPF | flame graphs, ftrace, BPF tools |

**Core mental model:** every user-space “slow” symptom eventually becomes one of:

1. **Not scheduled** (waiting for CPU / preempted / migrated)
2. **Waiting on memory** (fault, reclaim, TLB, NUMA remote)
3. **Waiting on I/O or interrupt** (block, net, IRQ softirq)
4. **Syscall / context-switch overhead** (too many trips into kernel)
5. **Lock / contention in kernel paths** (spinlocks, RCU, runqueue)

---

## 2. High-Level Kernel Architecture (Components)

```
┌─────────────────────────────────────────────────────────────┐
│                      User Space                             │
│   apps / libraries / glibc / runtimes (JVM, Go, etc.)       │
└──────────────────────────┬──────────────────────────────────┘
                           │ syscalls, signals, mmap, ioctl
┌──────────────────────────▼──────────────────────────────────┐
│                 Linux Kernel (ring 0)                        │
│  ┌──────────┐ ┌──────────┐ ┌──────────┐ ┌─────────────────┐ │
│  │ Process  │ │ Memory   │ │ VFS /    │ │ Networking      │ │
│  │ Mgmt +   │ │ Mgmt     │ │ Block I/O│ │ stack           │ │
│  │ Scheduler│ │ (MM)     │ │          │ │                 │ │
│  └──────────┘ └──────────┘ └──────────┘ └─────────────────┘ │
│  ┌──────────┐ ┌──────────┐ ┌──────────┐ ┌─────────────────┐ │
│  │ IRQ /    │ │ Drivers  │ │ cgroups /│ │ Security / LSM  │ │
│  │ SoftIRQ  │ │ + buses  │ │ namespaces│ │ (secondary for PE)│
│  └──────────┘ └──────────┘ └──────────┘ └─────────────────┘ │
└──────────────────────────┬──────────────────────────────────┘
                           │ MMIO, DMA, interrupts, ACPI/DT
┌──────────────────────────▼──────────────────────────────────┐
│              Hardware (CPU, RAM, NIC, disk, GPU, …)         │
└─────────────────────────────────────────────────────────────┘
```

### 2.1 Major Subsystems (what to study first)

| Subsystem | Role | PE focus |
|-----------|------|----------|
| **Scheduler (CFS / EEVDF, RT, DL)** | Assigns CPU time to tasks | latency, fairness, affinity, preemption |
| **Memory management (MM)** | pages, VMAs, reclaim, NUMA | faults, compaction, OOM, locality |
| **VFS + block layer** | files → pages → bio → device | I/O wait, queue depth, FS journal |
| **Networking** | sockets → sk_buff → NAPI/XDP | pps, RTT, softirq CPU burn |
| **IRQ / softirq / NAPI** | interrupt bottom halves | CPU steal by IRQ, latency spikes |
| **Drivers** | device-specific HW glue | DMA, MSI-X, offloads |
| **cgroups / namespaces** | resource limits & isolation | throttling, container PE |
| **Tracing / eBPF** | observe & optionally act | root-cause without guesswork |

---

## 3. Kernel Responsibilities (PE Lens)

### 3.1 Process & Thread Lifecycle

**Responsibilities**

- Create/destroy tasks (`fork`/`clone`/`exit`)
- Maintain task state: Running, Runnable, Sleeping (interruptible/uninterruptible), Stopped, Zombie
- Context switch: save/restore registers, switch address space (if needed), update accounting

**Performance implications**

- Context switches are cheap individually but **kill throughput** at high rate (cache/TLB warm-up lost).
- `D` state (uninterruptible sleep) often means **blocked in kernel I/O** — not “CPU hung.”
- Thread explosion → runqueue pressure, cache thrash, lock contention.

**Research prompts**

- When does `clone` share vs copy address space? (`CLONE_VM`, threads vs processes)
- How does voluntary vs involuntary preemption show up in `perf sched`?

---

### 3.2 CPU Scheduling

**Responsibilities**

- Pick next task on each CPU
- Balance load across CPUs / NUMA nodes
- Honor priorities, nice, RT policies, cgroup CPU quotas
- Decide wake affinity (which CPU gets a woken task)

**Key concepts for PE**

| Concept | Meaning | Why it hurts |
|---------|---------|--------------|
| Runqueue | per-CPU list of runnable tasks | long RQ → latency |
| Time slice / lag (EEVDF) | how long you keep the CPU | fairness vs throughput |
| Migration | move task to another CPU | cache cold start |
| Load balancing | periodic / idle pull | can fight affinity |
| CPU affinity (`taskset`) | pin work to cores | reduces migration; can cause imbalance |
| Soft affinity vs hard | preference vs bind | understand defaults |

**Hardware interaction**

- Scheduler decisions interact with **cache hierarchy**, **SMT (hyperthreads)**, **NUMA distance**, **turbo/P-states**, **C-states** (idle exit latency).

**Research prompts**

- CFS vs EEVDF: what changed for latency-sensitive workloads?
- How do `CONFIG_PREEMPT*` variants change latency vs throughput?
- What does `sched_wakeup` latency tell you about noisy neighbors?

---

### 3.3 Memory Management

**Responsibilities**

- Virtual memory per process (page tables, VMAs)
- Physical page allocation (buddy allocator, per-CPU pagesets)
- Demand paging, COW, anonymous vs file-backed pages
- Page cache (file data in RAM)
- Reclaim / compaction / OOM killer
- NUMA: local vs remote memory placement

**Performance implications**

| Symptom | Likely MM involvement |
|---------|------------------------|
| High minor faults | growing heap / first touch |
| High major faults | disk-backed page-ins (cold or thrashing) |
| High sys % with little app work | page reclaim, compaction, TLB shootdowns |
| Uneven performance across sockets | NUMA remote access |
| Latency spikes under memory pressure | reclaim + direct reclaim in alloc path |

**Hardware interaction**

- MMU walks page tables; TLB caches translations.
- Huge pages (THP / hugetlbfs) reduce TLB misses for large footprints.
- Memory bandwidth & latency are **first-class PE metrics** (not just “RAM size”).

**Research prompts**

- Page cache hit vs miss path for sequential vs random read.
- Cost of TLB shootdown IPIs on multi-socket systems.
- When does THP help vs cause latency (compaction/khugepaged)?

---

### 3.4 Virtual File System (VFS) & Block I/O

**Responsibilities**

- Uniform file API over many FS types
- dentry/inode caches
- Map `read`/`write`/`mmap` to page cache or O_DIRECT
- Block layer: bio → request → device queue (MQ)
- Elevators / I/O schedulers (none, mq-deadline, bfq, …)

**Performance implications**

- Buffered I/O: may look “fast” until writeback or reclaim hits.
- `O_DIRECT`: bypasses page cache — useful for DB; app must align & manage cache.
- Queue depth and interrupt coalescing dominate device latency/throughput.
- fsync / journal commits create **latency cliffs**.

**Hardware interaction**

- NVMe: many queues, MSI-X per queue → CPU locality matters.
- Disk vs SSD vs NVMe: different interrupt and DMA patterns.

---

### 3.5 Networking Stack

**Responsibilities**

- Socket API → TCP/UDP/IP → driver
- Packet buffering (`sk_buff`)
- Congestion control, retransmission, buffering
- SoftIRQ / NAPI polling for receive
- Optional fast paths: XDP, io_uring, kernel TLS, GRO/GSO

**Performance implications**

- Receive softirqs can **consume CPU** that apps need.
- Single-queue NIC → one CPU bottleneck; RSS/RPS/XPS for scale.
- Bufferbloat: large buffers → higher latency under load.
- Syscall-per-packet is expensive → batching / io_uring / AF_XDP.

**Hardware interaction**

- NIC DMA into rings; interrupts or busy-poll.
- Offloads: checksum, TSO/GRO, RSS hashing to queues/cores.

---

### 3.6 Interrupt Handling

**Responsibilities**

- Top half (hard IRQ): acknowledge HW quickly
- Bottom half (softirq / tasklet / workqueue): deferred work
- Distribute IRQs across CPUs (`/proc/irq`, `irqbalance`)

**PE rule of thumb**

> Hard IRQ must be short. SoftIRQ can steal app CPU and create latency jitter.

**Research prompts**

- How does NAPI trade interrupt rate for poll CPU?
- IRQ affinity vs application affinity — aligned or fighting?

---

### 3.7 Resource Control & Isolation

**Responsibilities**

- **cgroups v2**: cpu, memory, io, cpuset, pids limits
- **namespaces**: pid, mount, net, user, etc. (containers)
- Nice / RT priorities / `ulimit`

**Performance implications**

- CPU quota throttling looks like “mysterious slowdowns.”
- Memory.max → reclaim/OOM inside container while host looks fine.
- Shared kernel = shared IRQ, page cache, locks — isolation is partial.

---

## 4. Hardware Interaction Model

### 4.1 How Kernel Talks to Hardware

| Mechanism | Description | PE relevance |
|-----------|-------------|--------------|
| **MMIO** | Device registers mapped into kernel address space | driver latency, ordering |
| **Port I/O** | x86 in/out (legacy) | rare in modern PE paths |
| **DMA** | Device writes/reads RAM without CPU copy | zero-copy, cache coherency, IOMMU |
| **Interrupts / MSI-X** | Device signals CPU | latency vs CPU overhead |
| **Polling** | CPU checks device (NAPI, busy-poll) | lower latency, higher CPU |
| **ACPI / Device Tree** | describe HW topology | correct NUMA/IRQ setup |
| **IOMMU** | translate device DMA addresses | security + possible overhead |

### 4.2 CPU Topology (must-know for PE)

```
Socket (NUMA node)
  └── Core
        └── SMT thread (logical CPU)
              └── shared L1/L2 often; L3 often shared per CCX/die
```

**Implications**

- Pin latency-critical threads to **isolated cores** (`isolcpus`, `cpuset`).
- Avoid sharing SMT sibling with noisy work if latency-sensitive.
- Prefer memory local to the socket where the thread runs (`numactl`).

### 4.3 Power & Frequency Management

| Feature | Effect on performance |
|---------|------------------------|
| **P-states** (frequency scaling) | higher freq = faster; ramp time adds jitter |
| **C-states** (idle deepness) | deep idle → higher wake latency |
| **Turbo** | short bursts; thermal/power limited |
| **Idle governor** | trade power vs wakeup latency |

For low-latency PE work: often constrain C-states / use `performance` governor / isolate CPUs — measure, don’t assume.

### 4.4 Cache Coherency & False Sharing

- Kernel and user both suffer when threads bounce cache lines.
- Kernel structures (locks, atomics, per-CPU data) are designed to reduce this — user apps should too (`perf c2c`).

---

## 5. User ↔ Kernel Boundary (where PE often “pays”)

### 5.1 Syscall Path

```
user instruction (syscall / vdso)
  → privilege transition
  → kernel entry (save state)
  → subsystem work
  → possible sleep / schedule
  → return to user
```

**PE tactics**

- Reduce syscall rate (batch, mmap, io_uring, buffered I/O carefully).
- Prefer **vDSO** paths when available (`gettimeofday`, `clock_gettime`).
- Measure with `strace -c`, `perf trace`, BPF syscall latency histograms.

### 5.2 Context Switch Cost Drivers

- Register save/restore
- Cache/TLB footprint change
- Optional address-space switch (process vs thread)
- Kernel bookkeeping (accounting, security hooks)

### 5.3 Copy vs Zero-Copy

| Path | Copies | Typical use |
|------|--------|-------------|
| `read`/`write` | user↔kernel | simple apps |
| `sendfile` / `splice` | fewer | static file serve |
| `mmap` | page mapping | random access, large files |
| `io_uring` + fixed buffers | minimize | high IOPS services |
| XDP / AF_XDP | near zero | packet processing |

---

## 6. Observability Map (tools ↔ subsystems)

| Question | Start here |
|----------|------------|
| Who uses CPU? | `perf top`, `perf record/report`, `pidstat` |
| Why isn’t my thread running? | `perf sched`, `bpftrace` wakeup latency, `cyclictest` |
| Memory pressure? | `/proc/meminfo`, `sar -r`, `psi` (Pressure Stall Information) |
| Page faults? | `perf stat`, `ps -o min_flt,maj_flt`, `bpftrace` |
| I/O wait? | `iostat -xz`, `blktrace`/`bpftrace`, `iotop` |
| Network CPU burn? | softirq in `mpstat -I`, `perf`, ethtool stats |
| Kernel stack when blocked? | `perf`, `/proc/<pid>/stack`, `bpftrace` |
| Container throttle? | cgroup `cpu.stat`, `memory.events`, PSI |

**Pressure Stall Information (PSI)** — modern PE signal:

- `some` = at least one task stalled
- `full` = all non-idle tasks stalled (CPU/mem/io)

---

## 7. Performance Engineering Investigation Checklist

When a workload is “slow on Linux,” walk this order:

1. **Define SLI** — latency p99? throughput? CPU budget?
2. **CPU** — util, runqueue, steal, softirq, throttling (cgroup)
3. **Scheduling** — wakeup latency, migrations, affinity
4. **Memory** — PSI mem, faults, NUMA, reclaim, THP
5. **I/O** — await, queue depth, fsync, filesystem
6. **Network** — retrans, softirq, queue mapping, buffer sizes
7. **Kernel version / config / tuned profile** — defaults matter
8. **Confirm with tracing** — one flame graph / one histogram beats ten guesses

---

## 8. Research Topic Backlog (study order)

Suggested depth order for PE-focused kernel research:

### Tier A — Foundations

- [ ] Privilege levels, syscall entry/exit, vDSO
- [ ] Task struct, states, context switch
- [ ] Virtual memory: VMA, page table walk, fault path
- [ ] Page cache and writeback
- [ ] Interrupt top/bottom half and NAPI

### Tier B — Scheduler & Topology

- [ ] CFS / EEVDF basics and latency behavior
- [ ] SMP load balance and NUMA balancing
- [ ] CPU isolation, `nohz_full`, realtime lite setups
- [ ] SMT, cache domains, `lscpu` topology reading

### Tier C — Data Path Performance

- [ ] Block MQ and NVMe multi-queue
- [ ] TCP stack hot path; GRO/GSO/RSS
- [ ] io_uring completion model
- [ ] XDP / AF_XDP overview
- [ ] Zero-copy patterns and when copies still win (simplicity)

### Tier D — Control & Contention

- [ ] cgroups v2 cpu/memory/io controllers
- [ ] Locking: spinlock, mutex, RCU (concepts + when they show in profiles)
- [ ] TLB shootdown / IPI costs
- [ ] Kernel lock contention with `perf lock` / BPF

### Tier E — Measurement Mastery

- [ ] `perf` stat/record/script + flame graphs
- [ ] ftrace / tracepoints
- [ ] eBPF (`bpftrace`, BCC, or libbpf) for custom latency histograms
- [ ] PSI, `/proc`, `/sys` for continuous signals

---

## 9. Minimal Glossary (PE usage)

| Term | Short meaning |
|------|----------------|
| **Runnable** | wants CPU but waiting for a core |
| **Preemption** | kernel forcibly takes CPU for another task |
| **SoftIRQ** | deferred interrupt work in kernel context |
| **Page fault** | MMU miss → kernel fills mapping / page |
| **Page cache** | file bytes cached in RAM |
| **NUMA** | memory attached to specific CPU sockets |
| **RSS** | resident (physical) memory of a process |
| **Steal time** | CPU time taken by hypervisor (VMs) |
| **Tail latency** | high percentile (p99/p999) — often kernel-induced jitter |

---

## 10. How to Use These Notes

1. Pick one Tier A topic per study session.
2. For each topic, write answers to:
   - What does the kernel do?
   - Which HW mechanism is involved?
   - What user-visible metric moves?
   - Which tool proves it?
3. Tie every topic back to a real workload (e.g. CPU-bound validator, DICOM transfer, JVM service).

---

## 11. Quick Links for Primary Sources

- Kernel docs (in-tree): `Documentation/` — scheduler, mm, networking, admin-guide
- `man 7 cgroups`, `man 7 numa`, `man 2 perf_event_open`
- Brendan Gregg’s methodology (USE / RED) applied on Linux
- `perf-tools` / BCC / bpftrace examples for latency histograms

---

*Living document — expand each Tier item into its own deep-dive note as you research.*

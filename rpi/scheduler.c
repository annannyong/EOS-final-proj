#define _POSIX_C_SOURCE 200809L
#include "core.h"

#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PATIENTS 128
#define RESERVED_PHONE_SLOTS 12
#define PREVIOUS_MOVEMENTS 2
#define TASKS 256
#define EVENTS 60
#define NURSES 5
#define ROOMS 3
#define CLINIC_ROOMS (ROOMS + 1)
#define BEDS 10
#define TROLLEYS 3
#define SYMPTOMS 481
#define OWNER_SIZE 65

enum location { WAIT_A, ROOM_1, ROOM_2, ROOM_3, RESUS, SURGERY, STATION, BED_1, ENTRY = BED_1 + BEDS, TRIAGE_DESK, AMBULANCE_BAY, EXIT, SUPPORT, PARKING };
enum patient_status { TRIAGE, WAITING, CALLED, CONSULTING, WAIT_BED, IN_BED, DISCHARGED, TRIAGING, BED_RESERVED, MOVING_BED };
enum kind { AID, ON_SITE, ESCORT, TRIAGE_WORK, TRANSPORT };
enum progress { QUEUED, ASSIGNED, EN_ROUTE, ARRIVED, PICKED_UP, RETURNING, DONE };
enum source { MOBILE, GPIO, DEMO_BUTTON, SIMULATOR, SCENARIO, STAFF };

struct movement {
    int from, to;
    int64_t at;
    bool active, from_door, to_door, simulated;
};

struct approach {
    struct movement movement;
    int64_t elapsed;
};

struct patient {
    int id;
    int number;
    char owner[OWNER_SIZE];
    char symptoms[SYMPTOMS];
    enum patient_status status;
    int location, destination, level, demo_after_visit;
    bool needs_bed, simulated, ambulance, auto_managed, staff_managed;
    int64_t due;
    struct movement movement;
    struct approach previous[PREVIOUS_MOVEMENTS];
    int previous_count;
    int64_t registered, started, visit_finished;
    int bed_order;
};

struct task {
    int id;
    enum kind kind;
    enum progress progress;
    int patient, location, nurse, lease;
    int patient_number, reassignments;
    int trolley, bed, origin, origin_trolley, pickup_blend_ms;
    int64_t origin_elapsed, fetch_at;
    enum source source;
    int64_t created, assigned, accepted, arrived, finished;
    int64_t route_at, arrival_at, route_elapsed, return_at, due, assigned_sim;
    bool reminded, manual, auto_managed, delay_ack, simulated_patient;
    bool route_simulated, arrival_simulated, return_simulated;
};

struct history {
    int64_t time;
    const char *kind;
    char message[160];
};

static struct patient patients[PATIENTS];
static struct task tasks[TASKS];
static struct history history[EVENTS];
static int rooms[ROOMS], beds[BEDS], trolleys[TROLLEYS], resus_patient;
static int nurse_parking[NURSES + 1];
static void finish_returns(void);
static struct movement support_movement;
static int history_count, revision, scene, next_case, next_task, next_lease, next_bed_order;
static int next_number = 1, ack_timeout, walk_ms, phone_registrations;
static struct {
    bool configured, running;
    int seed, initial, speed, interval, spawned;
    uint32_t rng;
    int64_t clock, last_tick, next_arrival, bed_pressure_until;
} sim;
struct statistics {
    int completed, started, responded, preempted, reassigned;
    int64_t wait_ms, response_ms;
};

static struct statistics stats[2];
static int64_t now;
static char instance[64];

static const char *const locations[] = {
    "A", "R1", "R2", "R3", "ER", "OR", "NS", "B01", "B02", "B03", "B04", "B05",
    "B06", "B07", "B08", "B09", "B10", "ENTRY", "TRIAGE", "AMB", "EXIT", "SUP", "PARK"
};
static const char *const location_names[] = {
    "候診區 A", "診療室 1", "診療室 2", "診療室 3", "急救室", "手術室", "護理站",
    "B01", "B02", "B03", "B04", "B05", "B06", "B07", "B08", "B09", "B10",
    "急診入口", "檢傷區", "救護車入口", "出口", "支援待命區", "推床停放區"
};
static const char *const statuses[] = {
    "triage", "waiting", "called", "consulting", "wait_bed", "bed", "discharged", "triaging", "bed_reserved", "moving_bed"
};
static const char *const kinds[] = { "aid", "site", "escort", "triage", "transport" };
static const char *const kind_names[] = { "緊急評估", "現場求助", "一般帶位", "檢傷", "推床" };
static const char *const sources[] = { "mobile", "gpio", "demo_bell", "simulation", "scenario", "staff" };
static const char *const progresses[] = { "queued", "assigned", "en_route", "arrived", "picked_up", "returning", "done" };
static const int nurse_order[NURSES] = { 3, 4, 1, 2, 5 };
static const int call_order[CLINIC_ROOMS] = { RESUS, ROOM_2, ROOM_1, ROOM_3 };

static int64_t monotonic_ms(void)
{
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static void record_event(const char *kind, const char *format, ...)
{
    struct history *entry = &history[history_count++ % EVENTS];
    va_list args;
    va_start(args, format);
    vsnprintf(entry->message, sizeof(entry->message), format, args);
    va_end(args);
    entry->kind = kind;
    entry->time = (int64_t)time(NULL);
    ++revision;
}

#define record(...) record_event("schedule", __VA_ARGS__)

static void move_patient(struct patient *p, int from, bool from_door, int to, bool to_door)
{
    bool automated = p->auto_managed;
    struct movement previous = p->movement;
    int64_t elapsed = (previous.simulated ? sim.clock : now) - previous.at;
    if (previous.active && previous.to == from && previous.to_door == from_door &&
        elapsed < walk_ms) {
        if (p->previous_count == PREVIOUS_MOVEMENTS) {
            memmove(p->previous, p->previous + 1, sizeof(p->previous) - sizeof(p->previous[0]));
            --p->previous_count;
        }
        p->previous[p->previous_count++] = (struct approach){previous, elapsed > 0 ? elapsed : 0};
    } else if (!previous.active || elapsed != 0 || previous.from != from ||
               previous.from_door != from_door) {
        p->previous_count = 0;
    }
    p->movement = (struct movement){
        .from = from, .to = to, .from_door = from_door, .to_door = to_door,
        .active = true, .simulated = automated, .at = automated ? sim.clock : now
    };
}

static struct patient *patient_by_id(int id)
{
    for (int i = 0; id > 0 && i < PATIENTS; ++i)
        if (patients[i].id == id) return &patients[i];
    return NULL;
}

static struct patient *patient_by_owner(const char *owner)
{
    for (int i = 0; i < PATIENTS; ++i)
        if (patients[i].id && !strcmp(patients[i].owner, owner)) return &patients[i];
    return NULL;
}

static struct patient *new_patient(const char *owner, const char *symptoms, int location)
{
    for (int i = 0; i < PATIENTS; ++i) {
        if (patients[i].id) continue;
        patients[i] = (struct patient){
            .id = ++next_case, .number = next_number++, .registered = now,
            .started = -1, .visit_finished = -1, .location = location, .destination = -1
        };
        snprintf(patients[i].owner, OWNER_SIZE, "%s", owner);
        snprintf(patients[i].symptoms, SYMPTOMS, "%s", symptoms);
        return &patients[i];
    }
    return NULL;
}

static struct task *task_by_id(int id)
{
    for (int i = 0; id > 0 && i < TASKS; ++i)
        if (tasks[i].id == id) return &tasks[i];
    return NULL;
}

static bool urgent(enum kind kind)
{
    return kind == AID || kind == ON_SITE;
}

static struct task *patient_task(int patient, enum kind kind)
{
    struct task *latest = NULL;
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (task->id && task->patient == patient && task->kind == kind &&
            (!latest || task->id > latest->id)) latest = task;
    }
    return latest;
}

static struct task *active_aid(int patient)
{
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (task->id && task->patient == patient && urgent(task->kind) && task->progress != DONE)
            return task;
    }
    return NULL;
}

static struct task *nurse_task(int nurse)
{
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (task->id && task->nurse == nurse && task->progress >= ASSIGNED && task->progress < DONE)
            return task;
    }
    return NULL;
}

static struct task *new_task(enum kind kind, int location, int patient, enum source source)
{
    struct task *slot = NULL;
    for (int i = 0; i < TASKS; ++i) {
        if (!tasks[i].id) {
            slot = &tasks[i];
            break;
        }
        if (tasks[i].progress == DONE && (!slot || tasks[i].id < slot->id)) slot = &tasks[i];
    }
    if (slot) {
        *slot = (struct task){
            .id = ++next_task, .kind = kind, .location = location, .patient = patient,
            .created = now, .bed = -1, .origin = STATION, .accepted = -1, .arrived = -1, .finished = -1, .source = source,
            .auto_managed = source == SIMULATOR
        };
        struct patient *p = patient_by_id(patient);
        if (p) {
            slot->patient_number = p->number;
            slot->simulated_patient = p->simulated;
            record("%c%02d｜%s｜%s", p->simulated ? 'S' : 'P', p->number,
                   location_names[location], kind_names[kind]);
        }
        else record("%s｜%s", location_names[location], kind_names[kind]);
    }
    return slot;
}

static int available_trolley(void)
{
    for (int i = 0; i < TROLLEYS; ++i)
        if (!trolleys[i]) return i + 1;
    return 0;
}

static void free_trolley(struct task *task)
{
    if (task->trolley) trolleys[task->trolley - 1] = 0;
}

static void assign(struct task *task, int nurse)
{
    task->nurse = nurse;
    task->lease = ++next_lease;
    task->assigned = now;
    task->progress = ASSIGNED;
    task->reminded = false;
    task->assigned_sim = sim.clock;
    task->due = sim.clock + 1800;
    record("%s #%d 指派給 N%02d", kind_names[task->kind], task->id, nurse);
}

static int priority(const struct task *task)
{
    if (urgent(task->kind)) return task->source == SIMULATOR ? 1 : 0;
    return task->kind == ESCORT && task->source == SIMULATOR ? 3 : 2;
}

static bool reserve_intervention_nurse(const struct task *task)
{
    return task->auto_managed && task->source != MOBILE;
}

static int free_nurse(int except, bool reserve_intervention)
{
    for (int i = 0; i < NURSES; ++i) {
        int nurse = nurse_order[i];
        if (nurse == except || (reserve_intervention && nurse == NURSES)) continue;
        if (!nurse_task(nurse)) return nurse;
    }
    return 0;
}

static struct task *preemptible_task(const struct task *next)
{
    if (!urgent(next->kind)) return NULL;
    for (int i = 0; i < NURSES; ++i) {
        int nurse = nurse_order[i];
        if (reserve_intervention_nurse(next) && nurse == NURSES) continue;
        struct task *task = nurse_task(nurse);
        if (task && task->progress == ASSIGNED && !task->manual &&
            priority(task) > priority(next) &&
            (next->source != SIMULATOR || task->auto_managed)) return task;
    }
    return NULL;
}

static void dispatch(void)
{
    for (;;) {
        // Priority and access to the intervention nurse are separate scheduling rules.
        struct task *queues[4][2] = {0};
        for (int i = 0; i < TASKS; ++i) {
            struct task *task = &tasks[i];
            if (!task->id || task->progress != QUEUED) continue;
            const struct patient *p = patient_by_id(task->patient);
            if (p && p->status == MOVING_BED && urgent(task->kind)) continue;
            if (task->kind == TRANSPORT && (!available_trolley() || active_aid(task->patient))) continue;
            struct task **head = &queues[priority(task)][reserve_intervention_nurse(task)];
            if (!*head || task->id < (*head)->id) *head = task;
        }
        bool dispatched = false;
        for (size_t i = 0; i < sizeof(queues) / sizeof(queues[0]); ++i) {
            struct task *intervention = queues[i][false], *routine = queues[i][true];
            struct task *choices[] = {intervention, routine};
            if (routine && (!intervention || routine->id < intervention->id)) {
                choices[0] = routine;
                choices[1] = intervention;
            }
            for (size_t j = 0; j < sizeof(choices) / sizeof(choices[0]); ++j) {
                struct task *next = choices[j];
                if (!next) continue;
                int nurse = free_nurse(0, reserve_intervention_nurse(next));
                if (!nurse) {
                    struct task *replaced = preemptible_task(next);
                    if (!replaced) continue;
                    nurse = replaced->nurse;
                    replaced->progress = QUEUED;
                    replaced->nurse = 0;
                    if (replaced->kind == TRANSPORT) {
                        free_trolley(replaced);
                        replaced->trolley = 0;
                    }
                    ++stats[next->source == SIMULATOR].preempted;
                    record_event("preempt", "%s #%d 退回隊列，釋出 N%02d",
                                 kind_names[replaced->kind], replaced->id, nurse);
                }
                if (next->kind == TRANSPORT) {
                    next->trolley = available_trolley();
                    trolleys[next->trolley - 1] = next->id;
                }
                assign(next, nurse);
                dispatched = true;
                break;
            }
            if (dispatched) break;
        }
        if (!dispatched) return;
    }
}

static void check_timeouts(void)
{
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (!task->id || task->progress != ASSIGNED) continue;
        bool automated = task->auto_managed;
        if (automated && (!sim.running || !task->delay_ack || task->reassignments)) continue;
        int64_t elapsed = automated ? sim.clock - task->assigned_sim : now - task->assigned;
        if (elapsed < ack_timeout * INT64_C(1000)) continue;
        if (!task->reminded) {
            task->reminded = true;
            record_event("timeout", "N%02d 的任務 #%d 接單逾時", task->nurse, task->id);
        }
        int replacement = free_nurse(task->nurse, reserve_intervention_nurse(task));
        if (replacement) {
            ++stats[task->source == SIMULATOR].reassigned;
            ++task->reassignments;
            assign(task, replacement);
        }
    }
}

struct waiting_entry {
    struct patient *patient;
    const char *hold;
};

struct waiting_queue {
    struct waiting_entry entries[PATIENTS];
    int count;
};

static int compare_waiting(const void *left, const void *right)
{
    const struct patient *a = ((const struct waiting_entry *)left)->patient;
    const struct patient *b = ((const struct waiting_entry *)right)->patient;
    if (a->level != b->level) return a->level - b->level;
    return a->id - b->id;
}

static struct waiting_queue collect_waiting(void)
{
    struct waiting_queue queue = {0};
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        if (!p->id || p->status != WAITING) continue;
        const struct patient *demo_visit = patient_by_id(p->demo_after_visit);
        const char *hold = active_aid(p->id) ? "aid" :
                           demo_visit && demo_visit->status == CONSULTING ? "demo" : NULL;
        queue.entries[queue.count++] = (struct waiting_entry){.patient = p, .hold = hold};
    }
    qsort(queue.entries, queue.count, sizeof(queue.entries[0]), compare_waiting);
    return queue;
}

static bool eligible_for_room(const struct waiting_entry *entry, int room)
{
    return !entry->hold && entry->patient->status == WAITING &&
           entry->patient->ambulance == (room == RESUS);
}

static int clinic_occupant(int room)
{
    return room == RESUS ? resus_patient : rooms[room - ROOM_1];
}

static void call_patient(struct patient *p, int destination)
{
    int from = p->movement.active ? p->movement.to : p->location;
    p->status = CALLED;
    if (from == WAIT_A && p->movement.from == TRIAGE_DESK &&
        p->movement.at == (p->movement.simulated ? sim.clock : now))
        from = TRIAGE_DESK;
    p->destination = destination;
    p->due = sim.clock + walk_ms;
    move_patient(p, from, false, destination, true);
    record("叫號 %c%02d｜請至%s", p->simulated ? 'S' : 'P', p->number, location_names[destination]);
}

static void call_next(void)
{
    bool has_open_room = false;
    for (int room = ROOM_1; room <= RESUS; ++room)
        if (!clinic_occupant(room)) has_open_room = true;
    if (!has_open_room) return;

    const struct waiting_queue queue = collect_waiting();
    for (int i = 0; i < CLINIC_ROOMS; ++i) {
        int room = call_order[i];
        if (clinic_occupant(room)) continue;
        struct patient *next = NULL;
        for (int j = 0; j < queue.count; ++j) {
            if (eligible_for_room(&queue.entries[j], room)) {
                next = queue.entries[j].patient;
                break;
            }
        }
        if (!next) continue;
        call_patient(next, room);
        if (room == RESUS) {
            resus_patient = next->id;
            bool stays = support_movement.active && support_movement.from == RESUS &&
                         support_movement.at == (support_movement.simulated ? sim.clock : now);
            support_movement = next->movement;
            support_movement.from = stays ? RESUS : SUPPORT;
            support_movement.to_door = false;
            record_event("support", "D04 %s｜S%02d", stays ? "留在急救室支援" : "前往急救室支援",
                         next->number);
        } else {
            rooms[room - ROOM_1] = next->id;
        }
    }
}

static void fill_beds(void)
{
    for (int i = 0; i < BEDS; ++i) {
        if (beds[i]) continue;
        struct patient *next = NULL;
        for (int j = 0; j < PATIENTS; ++j) {
            struct patient *p = &patients[j];
            if (p->id && p->status == WAIT_BED && !active_aid(p->id) &&
                (!next || p->bed_order < next->bed_order)) next = p;
        }
        if (!next) return;
        struct task *task = new_task(TRANSPORT, next->location, next->id,
                                     next->simulated ? SIMULATOR : STAFF);
        if (!task) return;
        beds[i] = next->id;
        task->auto_managed = next->auto_managed;
        task->bed = BED_1 + i;
        next->status = BED_RESERVED;
        next->destination = task->bed;
        record("%s 已為 %c%02d 預留", locations[task->bed],
               next->simulated ? 'S' : 'P', next->number);
    }
}

static void settle(void)
{
    fill_beds();
    dispatch();
    call_next();
}

static struct task *bell(enum source source)
{
    record_event(source == GPIO ? "gpio" : "demo", "%s｜候診區 A 按鈴",
                 source == GPIO ? "GPIO" : "模擬按鈴");
    for (int i = 0; i < TASKS; ++i) {
        if (tasks[i].id && tasks[i].kind == ON_SITE && tasks[i].progress != DONE &&
            !tasks[i].patient) {
            if (source == GPIO) tasks[i].source = GPIO;
            return &tasks[i];
        }
    }
    return new_task(ON_SITE, WAIT_A, 0, source);
}

static void triage(struct patient *p, int level, bool bed)
{
    p->level = level;
    p->needs_bed = bed;
    if (p->status == TRIAGE) {
        p->status = WAITING;
        move_patient(p, TRIAGE_DESK, false, WAIT_A, false);
    }
    record("%c%02d 檢傷更新為第 %d 級", p->simulated ? 'S' : 'P', p->number, level);
}

static void reset_demo(const char *preset)
{
    memset(patients, 0, sizeof(patients));
    memset(tasks, 0, sizeof(tasks));
    memset(rooms, 0, sizeof(rooms));
    memset(beds, 0, sizeof(beds));
    memset(trolleys, 0, sizeof(trolleys));
    memset(nurse_parking, 0, sizeof(nurse_parking));
    history_count = 0;
    resus_patient = 0;
    support_movement = (struct movement){0};
    memset(&sim, 0, sizeof(sim));
    memset(&stats, 0, sizeof(stats));
    ++scene;
    next_number = 7;
    phone_registrations = 0;
    record("已載入展示場景");
    if (!strcmp(preset, "routine") || !strcmp(preset, "transport")) return;
    if (!strcmp(preset, "consult")) {
        next_number = 6;
        struct patient *waiting = new_patient("@waiting", "展示用候診病患", WAIT_A);
        waiting->status = WAITING;
        waiting->level = 4;
        next_number = 8;
        struct patient *p = new_patient("@p08", "展示用診療案件", ROOM_2);
        p->status = CONSULTING;
        p->level = 3;
        p->started = now;
        rooms[1] = p->id;
        waiting->demo_after_visit = p->id;
        record("D02 正在診療 P08");
        return;
    }
    struct patient *p = new_patient("@p07", "展示用求助病患", WAIT_A);
    p->level = 3;
    struct task *escort = new_task(ESCORT, WAIT_A, p->id, SCENARIO);
    assign(escort, 3);
    for (int i = 1; i < NURSES; ++i) {
        struct patient *other = new_patient("@escort", "展示用帶位病患", WAIT_A);
        struct task *busy = new_task(ESCORT, WAIT_A, other->id, SCENARIO);
        assign(busy, nurse_order[i]);
        busy->progress = ARRIVED;
        busy->accepted = now;
        busy->arrived = now;
    }
}

static char case_prefix(const struct patient *p)
{
    return p->simulated ? 'S' : 'P';
}

static bool start_visit(struct patient *p, int doctor)
{
    if (p->status != CALLED) return false;
    p->status = CONSULTING;
    p->location = p->destination;
    p->destination = -1;
    p->started = now;
    p->due = sim.clock + 10000 + walk_ms;
    move_patient(p, p->location, true, p->location, false);
    ++stats[p->simulated].started;
    stats[p->simulated].wait_ms += now - p->registered;
    record("D%02d 開始診療 %c%02d", doctor, case_prefix(p), p->number);
    return true;
}

static void discharge(struct patient *p, int from)
{
    p->status = DISCHARGED;
    move_patient(p, from, false, EXIT, false);
    p->due = sim.clock + 30000 + walk_ms;
    ++stats[p->simulated].completed;
}

static void release_room(struct patient *p)
{
    if (p->location == RESUS) {
        resus_patient = 0;
        bool automated = p->auto_managed;
        support_movement = (struct movement){
            .from = RESUS, .to = SUPPORT, .active = true, .simulated = automated,
            .at = automated ? sim.clock : now
        };
    } else if (p->location >= ROOM_1 && p->location <= ROOM_3) {
        rooms[p->location - ROOM_1] = 0;
    }
}

static bool finish_visit(struct patient *p, int doctor, bool bed)
{
    if (p->status != CONSULTING) return false;
    p->visit_finished = now;
    if (bed) {
        p->status = WAIT_BED;
        p->needs_bed = true;
        p->bed_order = ++next_bed_order;
    } else {
        release_room(p);
        discharge(p, p->location);
    }
    record("D%02d 完成 %c%02d 診療｜%s", doctor, case_prefix(p), p->number,
           bed ? "等待病床" : "離院");
    return true;
}

static bool release_bed(struct patient *p, const char *role_name)
{
    if (p->status != IN_BED || active_aid(p->id)) return false;
    beds[p->location - BED_1] = 0;
    discharge(p, p->location);
    record("%s 釋出 %s｜%c%02d 離院", role_name, locations[p->location], case_prefix(p), p->number);
    return true;
}

static const struct task *last_finished(int nurse)
{
    const struct task *last = NULL;
    for (int i = 0; i < TASKS; ++i) {
        const struct task *task = &tasks[i];
        if (task->id && task->nurse == nurse && task->progress == DONE &&
            (!last || task->finished > last->finished ||
             (task->finished == last->finished && task->id > last->id))) last = task;
    }
    return last;
}

static void accept_task(struct task *task, bool automated)
{
    task->origin_trolley = nurse_parking[task->nurse];
    task->origin = task->origin_trolley ? PARKING : STATION;
    if (task->kind == TRANSPORT && !task->origin_trolley) {
        const struct task *last = last_finished(task->nurse);
        if (last && last->kind != TRANSPORT) {
            int64_t elapsed = (last->return_simulated ? sim.clock : now) - last->return_at;
            if (elapsed >= 0 && elapsed < walk_ms) {
                task->origin = last->location;
                task->origin_elapsed = elapsed;
            }
        }
    }
    nurse_parking[task->nurse] = 0;
    task->progress = EN_ROUTE;
    task->accepted = now;
    task->route_simulated = automated;
    task->route_at = automated ? sim.clock : now;
    task->fetch_at = task->route_at + walk_ms;
    task->due = sim.clock + (task->kind == TRANSPORT ? 2 : 1) * walk_ms + 1000;
    record("N%02d 已接單並出發｜任務 #%d", task->nurse, task->id);
}

static void arrive_task(struct task *task, bool automated)
{
    task->progress = ARRIVED;
    task->arrived = now;
    task->route_elapsed = (task->route_simulated ? sim.clock : now) - task->route_at;
    task->arrival_simulated = automated;
    task->arrival_at = automated ? sim.clock : now;
    task->due = sim.clock + 3500;
    if (urgent(task->kind)) {
        ++stats[task->source == SIMULATOR].responded;
        stats[task->source == SIMULATOR].response_ms += now - task->created;
    }
    record("N%02d 已確認抵達%s｜任務 #%d",
           task->nurse, location_names[task->location], task->id);
}

static void complete_task(struct task *task, bool automated)
{
    task->progress = DONE;
    task->finished = now;
    task->return_simulated = automated;
    task->return_at = automated ? sim.clock : now;
    record("N%02d 完成%s｜任務 #%d", task->nurse, kind_names[task->kind], task->id);
}

static void staff_takes_patient(struct patient *p)
{
    p->auto_managed = false;
    p->staff_managed = true;
    if (p->movement.active && p->movement.simulated) {
        p->movement.at += now - sim.clock;
        p->movement.simulated = false;
    }
}

static void staff_takes_task(struct task *task)
{
    if (!task->auto_managed || task->progress == DONE) return;
    task->auto_managed = false;
    task->manual = true;
    if (task->progress == ASSIGNED) {
        task->assigned = now;
        task->reminded = false;
    }
    if (task->progress == EN_ROUTE && task->route_simulated) {
        task->route_at += now - sim.clock;
        task->fetch_at = task->route_at + walk_ms;
        task->route_simulated = false;
    }
    if ((task->progress == PICKED_UP || task->progress == ARRIVED) && task->arrival_simulated) {
        task->arrival_at += now - sim.clock;
        task->arrival_simulated = false;
    }
    if (task->progress == RETURNING && task->return_simulated) {
        task->return_at += now - sim.clock;
        task->return_simulated = false;
    }
    if (task->kind == TRIAGE_WORK) {
        struct patient *p = patient_by_id(task->patient);
        if (p) staff_takes_patient(p);
    }
    record_event("simulation", "N%02d 以手機接管任務 #%d", task->nurse, task->id);
}

static struct task *start_triage(struct patient *p, int nurse, bool automated)
{
    struct task *task = new_task(TRIAGE_WORK, TRIAGE_DESK, p->id, p->simulated ? SIMULATOR : STAFF);
    if (!task) return NULL;
    assign(task, nurse);
    task->auto_managed = automated;
    task->accepted = task->arrived = now;
    task->progress = ARRIVED;
    task->due = sim.clock + 1600;
    nurse_parking[nurse] = 0;
    p->status = TRIAGING;
    if (!automated) staff_takes_patient(p);
    record("N%02d 開始檢傷 %c%02d", nurse, case_prefix(p), p->number);
    return task;
}

static void finish_triage(struct task *task, struct patient *p, int level, bool bed, bool automated)
{
    p->status = TRIAGE;
    if (!automated) staff_takes_patient(p);
    triage(p, level, bed);
    complete_task(task, automated);
}

static void pickup_patient(struct task *task, struct patient *p, bool automated)
{
    task->progress = PICKED_UP;
    task->arrived = now;
    task->arrival_at = automated ? sim.clock : now;
    task->arrival_simulated = automated;
    task->route_elapsed = (task->route_simulated ? sim.clock : now) - task->route_at;
    if (task->route_elapsed < 2 * walk_ms)
        task->pickup_blend_ms = walk_ms / 4 < 750 ? walk_ms / 4 : 750;
    task->due = sim.clock + walk_ms + 1000;
    p->status = MOVING_BED;
    p->movement = (struct movement){0};
    p->previous_count = 0;
    release_room(p);
    record("N%02d 以 T%02d 接到 %c%02d｜前往 %s", task->nurse, task->trolley,
           case_prefix(p), p->number, locations[task->bed]);
}

static void deliver_patient(struct task *task, struct patient *p, bool automated)
{
    task->progress = RETURNING;
    task->return_simulated = automated;
    task->return_at = automated ? sim.clock : now;
    p->status = IN_BED;
    p->location = task->bed;
    p->destination = -1;
    p->due = sim.clock + (sim.bed_pressure_until > sim.clock ? 90000 : 22000) + walk_ms;
    for (int i = 0; i < TASKS; ++i) {
        struct task *waiting = &tasks[i];
        if (waiting->patient == p->id && waiting->progress == QUEUED && urgent(waiting->kind))
            waiting->location = p->location;
    }
    record("N%02d 確認 %c%02d 入住 %s｜歸還 T%02d", task->nurse, case_prefix(p), p->number,
           locations[p->location], task->trolley);
}

static void finish_returns(void)
{
    bool released = false;
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (!task->id || task->progress != RETURNING) continue;
        int64_t clock = task->return_simulated ? sim.clock : now;
        if (clock - task->return_at < walk_ms) continue;
        free_trolley(task);
        nurse_parking[task->nurse] = task->trolley;
        task->progress = DONE;
        task->finished = now;
        released = true;
        record("N%02d 已歸還 T%02d｜可派工", task->nurse, task->trolley);
    }
    if (released) settle();
}

static uint32_t random_next(void)
{
    uint32_t x = sim.rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return sim.rng = x;
}

static struct patient *spawn_patient(bool ambulance)
{
    int simulated = 0;
    for (int i = 0; i < PATIENTS; ++i)
        if (patients[i].simulated) ++simulated;
    if (simulated >= PATIENTS - RESERVED_PHONE_SLOTS) return NULL;
    struct patient *p = new_patient("@simulation", "自動模擬病患", WAIT_A);
    if (!p) return NULL;
    --next_number;
    p->number = ++sim.spawned;
    p->simulated = true;
    p->auto_managed = true;
    p->ambulance = ambulance;
    p->level = ambulance ? 1 : 2 + (int)(random_next() % 4);
    p->needs_bed = ambulance || sim.bed_pressure_until > sim.clock || random_next() % 4 == 0;
    p->due = sim.clock + walk_ms + (int)(random_next() % 5) * 500;
    move_patient(p, ambulance ? AMBULANCE_BAY : ENTRY, false, TRIAGE_DESK, false);
    if (ambulance) record_event("ambulance", "救護車抵達｜S%02d", p->number);
    record("S%02d 掛號｜%s", p->number, ambulance ? "救護車入口" : "急診入口");
    return p;
}

static void stress_tasks(enum kind kind, int limit, bool timeout)
{
    for (int i = 0; i < PATIENTS && limit > 0; ++i) {
        struct patient *p = &patients[i];
        if (!p->id || !p->simulated || !p->auto_managed || p->status == DISCHARGED ||
            active_aid(p->id)) continue;
        if (kind == ESCORT && p->location != WAIT_A) continue;
        bool duplicate = false;
        for (int j = 0; kind == ESCORT && j < TASKS; ++j)
            if (tasks[j].id && tasks[j].kind == ESCORT && tasks[j].patient == p->id &&
                tasks[j].progress != DONE) duplicate = true;
        if (duplicate) continue;
        struct task *t = new_task(kind, p->location, p->id, SIMULATOR);
        if (!t) return;
        t->delay_ack = timeout;
        --limit;
    }
}

static void advance_sim_clock(void)
{
    if (!sim.running) return;
    sim.clock += (now - sim.last_tick) * sim.speed;
    sim.last_tick = now;
}

static void simulation_tick(void)
{
    if (!sim.running) return;
    if (sim.clock >= sim.next_arrival) {
        sim.next_arrival = sim.clock + sim.interval * INT64_C(1000);
        if (spawn_patient((sim.spawned + 1) % 6 == 0) && sim.spawned % 9 == 0) {
            record_event("surge", "多位模擬病患同時求助");
            stress_tasks(AID, 6, false);
        }
    }
    for (int i = 0; i < TASKS; ++i) {
        struct task *t = &tasks[i];
        if (!t->id || !t->auto_managed || t->due > sim.clock) continue;
        struct patient *p = patient_by_id(t->patient);
        if (t->progress == ASSIGNED && (!t->delay_ack || t->reassignments))
            accept_task(t, true);
        else if (t->kind == TRANSPORT) {
            if (t->progress == EN_ROUTE && p && !active_aid(p->id)) pickup_patient(t, p, true);
            else if (t->progress == PICKED_UP && p) deliver_patient(t, p, true);
        } else if (t->kind == TRIAGE_WORK && t->progress == ARRIVED && p) {
            finish_triage(t, p, p->level, p->needs_bed, true);
        } else if (t->progress == EN_ROUTE) arrive_task(t, true);
        else if (t->progress == ARRIVED) complete_task(t, true);
    }
    settle();
    struct patient *next_triage = NULL;
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        if (!p->id || p->due > sim.clock || active_aid(p->id)) continue;
        if (p->status == DISCHARGED && p->simulated) {
            bool tasked = false;
            for (int j = 0; j < TASKS; ++j)
                if (tasks[j].id && tasks[j].patient == p->id && tasks[j].progress != DONE)
                    tasked = true;
            if (!tasked) *p = (struct patient){0};
        } else if (p->auto_managed && p->status == TRIAGE) {
            if (!next_triage || p->id < next_triage->id) next_triage = p;
        } else if (p->auto_managed && p->status == CALLED) {
            start_visit(p, p->destination == RESUS ? ROOMS + 1 : p->destination - ROOM_1 + 1);
        } else if (p->auto_managed && p->status == CONSULTING) {
            finish_visit(p, p->location == RESUS ? ROOMS + 1 : p->location - ROOM_1 + 1, p->needs_bed);
        } else if (p->auto_managed && p->status == IN_BED) {
            release_bed(p, "模擬照護");
        }
    }
    settle();
    int triage_nurse = next_triage ? free_nurse(0, true) : 0;
    if (triage_nurse) start_triage(next_triage, triage_nurse, true);
}

static bool phone_patient(const struct patient *p)
{
    return p && p->id && !p->simulated && p->owner[0] != '@';
}

static void enroll_phone_patient(struct patient *p)
{
    if (!phone_patient(p) || p->staff_managed || p->auto_managed || p->status == DISCHARGED) return;
    p->auto_managed = true;
    if (!p->level) {
        p->level = 3;
        p->needs_bed = sim.bed_pressure_until > sim.clock || p->number % 3 == 1;
    }
    if (p->movement.active && !p->movement.simulated) {
        p->movement.at += sim.clock - now;
        p->movement.simulated = true;
    }
    p->due = sim.clock + walk_ms;
}

static void enroll_phones(void)
{
    for (int i = 0; i < PATIENTS; ++i) enroll_phone_patient(&patients[i]);
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (task->id && task->source == MOBILE && task->progress <= ASSIGNED &&
            !task->manual && !task->auto_managed && phone_patient(patient_by_id(task->patient))) {
            task->auto_managed = true;
            task->assigned_sim = sim.clock;
            task->due = sim.clock + 1800;
        }
    }
}

static void rebase_task_clock(struct task *task)
{
    task->assigned_sim -= sim.clock;
    if (task->auto_managed) task->due -= sim.clock;
    if (task->route_simulated) {
        task->route_at -= sim.clock;
        task->fetch_at -= sim.clock;
    }
    if (task->arrival_simulated) task->arrival_at -= sim.clock;
    if (task->return_simulated) task->return_at -= sim.clock;
}

static void reset_simulation(int seed, int initial, int interval, int speed)
{
    for (int i = 0; i < TASKS; ++i) {
        struct task *t = &tasks[i];
        if (!t->id) continue;
        if (t->simulated_patient) {
            if (t->source == SIMULATOR || t->kind == TRIAGE_WORK ||
                (t->kind == TRANSPORT && t->progress < RETURNING)) {
                if (t->kind == TRANSPORT && t->progress != DONE) free_trolley(t);
                *t = (struct task){0};
                continue;
            }
            t->patient = t->patient_number = 0;
            t->simulated_patient = false;
        }
        rebase_task_clock(t);
    }
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        if (p->simulated) *p = (struct patient){0};
        else if (p->id) {
            if (p->auto_managed) p->due -= sim.clock;
            if (p->movement.simulated) p->movement.at -= sim.clock;
            for (int j = 0; j < p->previous_count; ++j)
                if (p->previous[j].movement.simulated) p->previous[j].movement.at -= sim.clock;
        }
    }
    for (int i = 0; i < ROOMS; ++i)
        if (!patient_by_id(rooms[i])) rooms[i] = 0;
    for (int i = 0; i < BEDS; ++i)
        if (!patient_by_id(beds[i])) beds[i] = 0;
    if (!patient_by_id(resus_patient)) {
        resus_patient = 0;
        support_movement = (struct movement){0};
    }
    memset(&sim, 0, sizeof(sim));
    stats[1] = (struct statistics){0};
    sim.configured = true;
    sim.seed = seed;
    sim.rng = (uint32_t)seed;
    sim.initial = initial;
    sim.interval = interval;
    sim.speed = speed;
    sim.next_arrival = interval * INT64_C(1000);
    ++scene;
    record_event("simulation", "已重設模擬場景｜Seed %d", seed);
    for (int i = 0; i < initial; ++i) {
        struct patient *p = spawn_patient(i % 6 == 5);
        p->movement.at = i * 300;
        p->due += p->movement.at;
    }
    settle();
}

struct output {
    char *cursor;
    size_t remaining;
};

static void append(struct output *out, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int count = vsnprintf(out->cursor, out->remaining, format, args);
    va_end(args);
    if (count < 0 || (size_t)count >= out->remaining) {
        out->remaining = 0;
        return;
    }
    out->cursor += count;
    out->remaining -= count;
}

static void json_string(struct output *out, const char *value)
{
    append(out, "\"");
    for (const unsigned char *c = (const unsigned char *)value; *c; ++c) {
        if (*c == '\\' || *c == '"') append(out, "\\%c", *c);
        else if (*c < 32) append(out, "\\u%04x", *c);
        else append(out, "%c", *c);
    }
    append(out, "\"");
}

static void movement_json(struct output *out, const struct movement *movement)
{
    if (!movement->active) {
        append(out, "null");
        return;
    }
    append(out, "{\"from\":\"%s\",\"to\":\"%s\",\"at\":%" PRId64
           ",\"from_door\":%s,\"to_door\":%s,\"simulated\":%s}",
           locations[movement->from], locations[movement->to], movement->at,
           movement->from_door ? "true" : "false", movement->to_door ? "true" : "false",
           movement->simulated ? "true" : "false");
}

static void simulation_json(struct output *out)
{
    append(out, "{\"configured\":%s,\"running\":%s,\"seed\":%d,\"initial\":%d,"
           "\"interval\":%d,\"speed\":%d,\"clock_ms\":%" PRId64 ",\"spawned\":%d}",
           sim.configured ? "true" : "false", sim.running ? "true" : "false",
           sim.configured ? sim.seed : 42, sim.configured ? sim.initial : 12,
           sim.configured ? sim.interval : 8, sim.configured ? sim.speed : 1, sim.clock, sim.spawned);
}

static int64_t waiting_seconds(const struct patient *p)
{
    return ((p->started < 0 ? now : p->started) - p->registered) / 1000;
}

static const char *clinic_stage(const struct patient *p, int room)
{
    if (!p) return room == RESUS ? "standby" : "available";
    if (p->status == CALLED) {
        int64_t clock = p->movement.simulated ? sim.clock : now;
        return clock - p->movement.at < walk_ms ? "heading_to_room" : "at_room";
    }
    return statuses[p->status];
}

static const char *clinic_doctor_stage(const struct patient *p, int room, const char *stage)
{
    if (room == RESUS && (!p || p->status == CALLED) && support_movement.active) {
        int64_t clock = support_movement.simulated ? sim.clock : now;
        if (clock - support_movement.at < walk_ms) {
            if (support_movement.to == SUPPORT) return "returning_to_support";
            if (support_movement.from == SUPPORT) return "heading_to_er";
        }
    }
    return stage;
}

static void clinic_case_json(struct output *out, const struct patient *p)
{
    if (p) append(out, "\"%c%02d\"", case_prefix(p), p->number);
    else append(out, "null");
}

static int forecast_room(const struct waiting_entry *entry, const int *turns)
{
    int next = -1;
    for (int i = 0; i < CLINIC_ROOMS; ++i) {
        int room = call_order[i];
        if (eligible_for_room(entry, room) &&
            (next < 0 || turns[room - ROOM_1] < turns[next - ROOM_1])) next = room;
    }
    return next;
}

static void clinic_schedule_json(struct output *out)
{
    const struct waiting_queue queue = collect_waiting();
    int projected_rooms[PATIENTS];
    int turns[CLINIC_ROOMS] = {0};
    int waiting[CLINIC_ROOMS] = {0};
    const struct patient *occupants[CLINIC_ROOMS];
    const struct patient *up_next[CLINIC_ROOMS] = {0};
    for (int i = 0; i < CLINIC_ROOMS; ++i) {
        const struct patient *p = patient_by_id(clinic_occupant(ROOM_1 + i));
        occupants[i] = p;
        // Each occupied room consumes a turn. Rooms awaiting bed transfer consume one extra.
        if (p) turns[i] = (p->status == WAIT_BED || p->status == BED_RESERVED) ? 2 : 1;
    }
    for (int i = 0; i < queue.count; ++i) {
        int room = forecast_room(&queue.entries[i], turns);
        projected_rooms[i] = room;
        if (room < 0) continue;
        int index = room - ROOM_1;
        if (!up_next[index]) up_next[index] = queue.entries[i].patient;
        ++waiting[index];
        ++turns[index];
    }

    append(out, "{\"rooms\":[");
    for (int i = 0; i < CLINIC_ROOMS; ++i) {
        int room = ROOM_1 + i;
        const struct patient *p = occupants[i];
        const char *stage = clinic_stage(p, room);
        append(out, "%s{\"location\":\"%s\",\"doctor\":\"D%02d\",\"stage\":\"%s\","
               "\"doctor_stage\":\"%s\",\"patient\":", i ? "," : "", locations[room], i + 1, stage,
               clinic_doctor_stage(p, room, stage));
        clinic_case_json(out, p);
        append(out, ",\"consultation_seconds\":");
        if (p && p->started >= 0) {
            int64_t end = p->visit_finished >= 0 ? p->visit_finished : now;
            append(out, "%" PRId64, (end - p->started) / 1000);
        } else append(out, "null");
        append(out, ",\"waiting_count\":%d,\"next_patient\":", waiting[i]);
        clinic_case_json(out, up_next[i]);
        append(out, "}");
    }

    append(out, "],\"queue\":[");
    for (int i = 0; i < queue.count; ++i) {
        const struct waiting_entry *entry = &queue.entries[i];
        const struct patient *p = entry->patient;
        append(out, "%s{\"rank\":%d,\"patient_id\":%d,\"patient\":", i ? "," : "", i + 1, p->id);
        clinic_case_json(out, p);
        append(out, ",\"level\":%d,\"wait_seconds\":%" PRId64 ",\"hold\":", p->level, waiting_seconds(p));
        if (entry->hold) json_string(out, entry->hold);
        else append(out, "null");
        append(out, ",\"projected_room\":");
        if (projected_rooms[i] >= 0) json_string(out, locations[projected_rooms[i]]);
        else append(out, "null");
        append(out, "}");
    }
    append(out, "]}");
}

static void patient_json(struct output *out, const struct patient *p)
{
    append(out, "{\"id\":%d,\"code\":\"%c%02d\",\"status\":\"%s\",\"location\":\"%s\","
           "\"simulated\":%s,\"auto_managed\":%s,\"ambulance\":%s,\"destination\":", p->id, case_prefix(p), p->number,
           statuses[p->status], locations[p->location], p->simulated ? "true" : "false",
           p->auto_managed ? "true" : "false", p->ambulance ? "true" : "false");
    if (p->destination < 0) append(out, "null");
    else json_string(out, locations[p->destination]);
    append(out, ",\"level\":%d,\"needs_bed\":%s,\"wait_seconds\":%" PRId64
           ",\"bed_order\":%d,\"waiting_clock\":%s,\"owner\":",
           p->level, p->needs_bed ? "true" : "false", waiting_seconds(p), p->bed_order,
           p->started < 0 && p->status != DISCHARGED ? "true" : "false");
    json_string(out, p->owner);
    append(out, ",\"symptoms\":");
    json_string(out, p->symptoms);
    append(out, ",\"movement\":");
    movement_json(out, &p->movement);
    append(out, ",\"previous_movements\":[");
    for (int i = 0; i < p->previous_count; ++i) {
        const struct approach *approach = &p->previous[i];
        append(out, "%s{\"elapsed\":%" PRId64 ",\"movement\":",
               i ? "," : "", approach->elapsed);
        movement_json(out, &approach->movement);
        append(out, "}");
    }
    append(out, "]}");
}

static void task_json(struct output *out, const struct task *t)
{
    append(out, "{\"id\":%d,\"kind\":\"%s\",\"status\":\"%s\",\"location\":\"%s\","
           "\"patient_id\":%d,\"patient\":", t->id, kinds[t->kind], progresses[t->progress],
           locations[t->location], t->patient);
    if (t->patient_number) append(out, "\"%c%02d\"", t->simulated_patient ? 'S' : 'P', t->patient_number);
    else append(out, "null");
    append(out, ",\"nurse\":");
    if (t->nurse) append(out, "\"N%02d\"", t->nurse);
    else append(out, "null");
    append(out, ",\"lease\":%d,\"timed_out\":%s,\"ack_seconds\":", t->lease,
           t->reminded ? "true" : "false");
    if (t->accepted < 0) append(out, "null");
    else append(out, "%" PRId64, (t->accepted - t->created) / 1000);
    append(out, ",\"travel_seconds\":");
    if (t->arrived < 0) append(out, "null");
    else append(out, "%" PRId64, (t->arrived - t->accepted) / 1000);
    append(out, ",\"source\":\"%s\",\"priority\":%d,\"reassignments\":%d,\"manual\":%s,\"auto_managed\":%s,"
           "\"created_ms\":%" PRId64 ",\"assigned_ms\":%" PRId64 ",\"accepted_ms\":%" PRId64
           ",\"arrived_ms\":%" PRId64 ",\"finished_ms\":%" PRId64
           ",\"route_at\":%" PRId64 ",\"arrival_at\":%" PRId64 ",\"route_elapsed\":%" PRId64
           ",\"return_at\":%" PRId64 ",\"route_simulated\":%s,\"arrival_simulated\":%s,\"return_simulated\":%s"
           ",\"origin\":\"%s\",\"origin_trolley\":%d",
           sources[t->source], priority(t), t->reassignments, t->manual ? "true" : "false",
           t->auto_managed ? "true" : "false", t->created, t->lease ? t->assigned : -1, t->accepted, t->arrived, t->finished,
           t->route_at, t->arrival_at, t->route_elapsed, t->return_at,
           t->route_simulated ? "true" : "false", t->arrival_simulated ? "true" : "false",
           t->return_simulated ? "true" : "false", locations[t->origin], t->origin_trolley);
    if (t->kind == TRANSPORT) {
        const char *phase = progresses[t->progress];
        if (t->progress == EN_ROUTE) {
            int64_t clock = t->route_simulated ? sim.clock : now;
            phase = clock < t->fetch_at ? "fetch_cart" :
                    clock < t->fetch_at + walk_ms ? "to_patient" : "awaiting_pickup";
        } else if (t->progress == PICKED_UP) {
            int64_t clock = t->arrival_simulated ? sim.clock : now;
            phase = clock < t->arrival_at + walk_ms ? "to_bed" : "awaiting_delivery";
        }
        append(out, ",\"destination\":\"%s\",\"trolley\":", locations[t->bed]);
        if (t->trolley) append(out, "\"T%02d\"", t->trolley);
        else append(out, "null");
        append(out, ",\"phase\":\"%s\",\"waiting_for_trolley\":%s,"
               "\"origin_elapsed\":%" PRId64 ",\"fetch_at\":%" PRId64 ",\"pickup_blend_ms\":%d", phase,
               t->progress == QUEUED && !available_trolley() ? "true" : "false",
               t->origin_elapsed, t->fetch_at, t->pickup_blend_ms);
    }
    append(out, "}");
}

static void snapshot(struct output *out)
{
    append(out, "{\"instance\":\"%s\",\"revision\":%d,\"scene\":%d,"
           "\"clock_ms\":%" PRId64 ",\"walk_ms\":%d,\"simulation\":",
           instance, revision, scene, now, walk_ms);
    simulation_json(out);
    append(out, ",\"attendance\":{\"phone_registered\":%d,\"system_generated\":%d}",
           phone_registrations, sim.spawned);
    append(out, ",\"clinic_schedule\":");
    clinic_schedule_json(out);
    append(out, ",\"statistics\":{\"completed\":%d,\"preempted\":%d,\"reassigned\":%d,"
           "\"wait_count\":%d,\"response_count\":%d,\"wait_ms\":%" PRId64
           ",\"response_ms\":%" PRId64 "},\"patients\":[",
           stats[0].completed + stats[1].completed, stats[0].preempted + stats[1].preempted,
           stats[0].reassigned + stats[1].reassigned, stats[0].started + stats[1].started,
           stats[0].responded + stats[1].responded, stats[0].wait_ms + stats[1].wait_ms,
           stats[0].response_ms + stats[1].response_ms);
    const char *separator = "";
    for (int i = 0; i < PATIENTS; ++i) {
        if (!patients[i].id) continue;
        append(out, "%s", separator);
        patient_json(out, &patients[i]);
        separator = ",";
    }
    append(out, "],\"tasks\":[");
    separator = "";
    for (int i = 0; i < TASKS; ++i) {
        if (!tasks[i].id) continue;
        append(out, "%s", separator);
        task_json(out, &tasks[i]);
        separator = ",";
    }
    append(out, "],\"rooms\":[");
    for (int i = 0; i < ROOMS; ++i)
        append(out, "%s{\"location\":\"R%d\",\"doctor\":\"D%02d\",\"patient_id\":%d}",
               i ? "," : "", i + 1, i + 1, rooms[i]);
    append(out, "],\"beds\":[");
    for (int i = 0; i < BEDS; ++i) {
        const struct patient *p = patient_by_id(beds[i]);
        append(out, "%s{\"location\":\"%s\",\"patient_id\":%d,\"status\":\"%s\"}", i ? "," : "",
               locations[BED_1 + i], beds[i], !p ? "available" : p->status == IN_BED ? "occupied" : "reserved");
    }
    append(out, "],\"trolleys\":[");
    for (int i = 0; i < TROLLEYS; ++i) {
        const struct task *task = task_by_id(trolleys[i]);
        append(out, "%s{\"id\":\"T%02d\",\"task_id\":%d,\"status\":\"%s\"}", i ? "," : "",
               i + 1, trolleys[i], !task ? "available" : task->progress == ASSIGNED ? "reserved" : "in_use");
    }
    append(out, "],\"resources\":[{\"location\":\"ER\",\"status\":\"%s\","
           "\"doctor\":\"D04\",\"patient_id\":%d},"
           "{\"location\":\"OR\",\"status\":\"standby\"}],\"staff\":[",
           resus_patient ? "busy" : "standby", resus_patient);
    for (int i = 1; i <= NURSES; ++i) {
        const struct task *task = nurse_task(i);
        append(out, "%s{\"id\":\"N%02d\",\"kind\":\"nurse\",\"status\":\"%s\",\"parking_slot\":%d}",
               i == 1 ? "" : ",", i, task ? progresses[task->progress] : "available", nurse_parking[i]);
    }
    for (int i = 1; i <= 6; ++i) {
        bool busy = i <= ROOMS ? rooms[i - 1] != 0 : i == ROOMS + 1 && resus_patient;
        append(out, ",{\"id\":\"D%02d\",\"kind\":\"%s\",\"status\":\"%s\",\"movement\":", i,
               i <= ROOMS ? "doctor" : "specialist", busy ? "busy" : "available");
        movement_json(out, i == ROOMS + 1 ? &support_movement : &(struct movement){0});
        append(out, "}");
    }
    append(out, "],\"events\":[");
    for (int i = 0; i < history_count && i < EVENTS; ++i) {
        const struct history *event = &history[(history_count - 1 - i) % EVENTS];
        append(out, "%s{\"time\":%" PRId64 ",\"kind\":\"%s\",\"message\":",
               i ? "," : "", event->time, event->kind);
        json_string(out, event->message);
        append(out, "}");
    }
    append(out, "]}");
}

static int positive(const char *value)
{
    if (!*value) return 0;
    char *end;
    long number = strtol(value, &end, 10);
    return !*end && number > 0 && number <= INT_MAX ? (int)number : 0;
}

static const char *simulation_command(char **args, int count)
{
    if (count < 2) return "invalid";
    const char *action = args[1];
    bool resetting = !strcmp(action, "reset");
    bool starting = !strcmp(action, "start");
    if ((resetting || starting) && count == 6) {
        int seed = positive(args[2]), initial = positive(args[3]);
        int interval = positive(args[4]), speed = positive(args[5]);
        if (!seed || initial < 10 || initial > 15 || interval < 2 || interval > 120 ||
            speed < 1 || speed > 4) return "invalid";
        if (resetting || !sim.configured) {
            int available = 0;
            for (int i = 0; i < PATIENTS; ++i)
                if (!patients[i].id || patients[i].simulated) ++available;
            if (available < initial) return "capacity";
            reset_simulation(seed, initial, interval, speed);
        }
        if (resetting) return NULL;
    }
    if (!sim.configured) return "transition";
    if (starting && count == 6) {
        if (!sim.running) {
            enroll_phones();
            sim.running = true;
            sim.last_tick = now;
            record_event("simulation", "已開始自動模擬");
        }
    } else if (!strcmp(action, "pause") && count == 2) {
        if (sim.running) {
            simulation_tick();
            finish_returns();
            sim.running = false;
            record_event("simulation", "已暫停自動模擬");
        }
    } else if (!strcmp(action, "configure") && count == 4) {
        int interval = positive(args[2]), speed = positive(args[3]);
        if (interval < 2 || interval > 120 || speed < 1 || speed > 4) return "invalid";
        simulation_tick();
        if (interval != sim.interval) sim.next_arrival = sim.clock + interval * INT64_C(1000);
        sim.interval = interval;
        sim.speed = speed;
        record_event("simulation", "到院間隔 %d 秒｜模擬速度 %d 倍", interval, speed);
    } else if (!strcmp(action, "event") && count == 3) {
        const char *event = args[2];
        if (!strcmp(event, "ambulance")) {
            if (!spawn_patient(true)) return "capacity";
        } else if (!strcmp(event, "surge")) {
            record_event("surge", "多位模擬病患同時求助");
            stress_tasks(ESCORT, NURSES - 1, false);
            dispatch();
            stress_tasks(AID, NURSES + 1, false);
        } else if (!strcmp(event, "timeout")) {
            stress_tasks(AID, 1, true);
            record_event("simulation", "安排模擬接單逾時案例");
        } else if (!strcmp(event, "beds")) {
            sim.bed_pressure_until = sim.clock + 90000;
            for (int i = 0; i < PATIENTS; ++i) {
                struct patient *p = &patients[i];
                if (!p->id || !p->auto_managed) continue;
                if (p->status < WAIT_BED || p->status == TRIAGING) p->needs_bed = true;
                if (p->status == IN_BED) p->due = sim.bed_pressure_until + walk_ms;
            }
            record_event("bed_pressure", "床位壓力情境｜延長模擬留觀");
        } else return "invalid";
        settle();
    } else return "invalid";
    return NULL;
}

static int role(const char *value, char prefix, int maximum)
{
    if (strlen(value) != 3 || value[0] != prefix || value[1] != '0') return 0;
    int index = value[2] - '0';
    return index > 0 && index <= maximum ? index : 0;
}

static int location_id(const char *value)
{
    for (size_t i = 0; i < sizeof(locations) / sizeof(locations[0]); ++i)
        if (!strcmp(value, locations[i])) return (int)i;
    return -1;
}

static bool valid_owner(const char *value)
{
    return strlen(value) == 64 && strspn(value, "0123456789abcdef") == 64;
}

static const char *task_action(char **args, struct output *out)
{
    struct task *task = task_by_id(positive(args[2]));
    int nurse = role(args[1], 'N', NURSES);
    if (!task) return "not_found";
    if (!nurse || task->nurse != nurse || task->lease != positive(args[3])) return "assignment";
    const char *action = args[4];
    if (!strcmp(action, "takeover")) {
        if (!task->auto_managed || task->progress < ASSIGNED || task->progress == DONE) return "transition";
    } else if (!strcmp(action, "accept")) {
        if (task->kind == TRIAGE_WORK || task->progress < ASSIGNED) return "transition";
        if (task->progress == ASSIGNED) accept_task(task, false);
    } else if (!strcmp(action, "pickup") || !strcmp(action, "deliver")) {
        if (task->kind != TRANSPORT) return "transition";
        bool pickup = !strcmp(action, "pickup");
        enum progress required = pickup ? EN_ROUTE : PICKED_UP;
        if (task->progress < required) return "transition";
        if (task->progress == required) {
            struct patient *p = patient_by_id(task->patient);
            if (!p || p->status != (pickup ? BED_RESERVED : MOVING_BED) ||
                (pickup && active_aid(p->id))) return "transition";
            if (pickup) pickup_patient(task, p, false);
            else deliver_patient(task, p, false);
        }
    } else if (!strcmp(action, "arrive")) {
        if (task->kind == TRANSPORT || task->kind == TRIAGE_WORK) return "transition";
        if (task->progress < EN_ROUTE) return "transition";
        if (task->progress == EN_ROUTE) arrive_task(task, false);
    } else if (!strcmp(action, "link")) {
        if (task->kind != ON_SITE || task->progress != ARRIVED) return "transition";
        struct patient *p = patient_by_id(positive(args[5]));
        if (!p || p->location != task->location || p->status == DISCHARGED ||
            p->status == MOVING_BED) return "location";
        if (task->patient && task->patient != p->id) return "transition";
        if (!task->patient) {
            if (active_aid(p->id)) return "active_aid";
            task->patient = p->id;
            task->patient_number = p->number;
            task->simulated_patient = p->simulated;
            record("N%02d 確認現場求助病患為 %c%02d", nurse, case_prefix(p), p->number);
        }
    } else if (!strcmp(action, "complete")) {
        if (task->kind == TRANSPORT || task->progress < ARRIVED ||
            (task->kind == ON_SITE && !task->patient))
            return "transition";
        int level = positive(args[5]);
        if ((strcmp(args[5], "0") && (level < 1 || level > 5)) ||
            (strcmp(args[6], "0") && strcmp(args[6], "1"))) return "invalid";
        if (task->progress == ARRIVED) {
            struct patient *p = patient_by_id(task->patient);
            bool bed = !strcmp(args[6], "1");
            if (task->kind == TRIAGE_WORK) {
                if (!p || p->status != TRIAGING || !level) return "transition";
                staff_takes_task(task);
                finish_triage(task, p, level, bed, false);
            } else {
                staff_takes_task(task);
                if (p && level && p->status != DISCHARGED && urgent(task->kind)) triage(p, level, bed);
                complete_task(task, false);
            }
        }
    } else return "invalid";
    staff_takes_task(task);
    struct task result = *task;
    settle();
    task_json(out, &result);
    return NULL;
}

static const char *command(char *line, struct output *out)
{
    char *args[8] = {0};
    int count = 0;
    for (char *part = line; part;) {
        if (count == 8) return "invalid";
        args[count++] = part;
        char *end = strchr(part, '\t');
        if (end) *end = '\0';
        part = end ? end + 1 : NULL;
    }
    const char *op = args[0];
    if (!strcmp(op, "STATE") && count == 1) {
        snapshot(out);
    } else if (!strcmp(op, "REGISTER") && count == 4) {
        int location = location_id(args[2]);
        if (!valid_owner(args[1]) || location != WAIT_A || !*args[3] ||
            strlen(args[3]) >= SYMPTOMS) return "invalid";
        struct patient *p = patient_by_owner(args[1]);
        if (p && p->status == DISCHARGED) return "closed";
        if (!p) {
            p = new_patient(args[1], args[3], location);
            if (!p) return "capacity";
            ++phone_registrations;
            if (sim.configured) enroll_phone_patient(p);
            move_patient(p, ENTRY, false, TRIAGE_DESK, false);
            record("P%02d 掛號｜%s", p->number, location_names[location]);
        }
        patient_json(out, p);
    } else if (!strcmp(op, "HELP") && count == 3) {
        struct patient *p = patient_by_id(positive(args[1]));
        if (!p || (strcmp(p->owner, args[2]))) return "not_found";
        struct task *task = active_aid(p->id);
        if (!task) {
            if (p->status == DISCHARGED) return "closed";
            task = new_task(AID, p->location, p->id, MOBILE);
            if (!task) return "capacity";
            task->auto_managed = sim.configured && phone_patient(p);
        }
        settle();
        task_json(out, task);
    } else if (!strcmp(op, "TASK") && count == 8) {
        if (strcmp(args[7], instance)) return "assignment";
        return task_action(args, out);
    } else if (!strcmp(op, "TRIAGE_START") && count == 4) {
        int nurse = role(args[1], 'N', NURSES);
        struct patient *p = patient_by_id(positive(args[2]));
        if (!nurse || strcmp(args[3], instance)) return "assignment";
        if (!p) return "not_found";
        struct task *task = patient_task(p->id, TRIAGE_WORK);
        if (task && task->nurse == nurse) {
            if (task->progress == ARRIVED) staff_takes_task(task);
            task_json(out, task);
        } else {
            if (nurse_task(nurse) || p->status != TRIAGE || active_aid(p->id)) return "transition";
            task = start_triage(p, nurse, false);
            if (!task) return "capacity";
            task_json(out, task);
        }
    } else if (!strcmp(op, "VISIT") && count == 5) {
        int doctor = role(args[1], 'D', ROOMS + 1);
        struct patient *p = patient_by_id(positive(args[2]));
        if (!doctor || !p || (doctor == ROOMS + 1 ? resus_patient : rooms[doctor - 1]) != p->id)
            return "assignment";
        if (!strcmp(args[3], "takeover") && p->auto_managed &&
            (p->status == CALLED || p->status == CONSULTING)) {
            staff_takes_patient(p);
            record_event("simulation", "D%02d 接管 %c%02d 的診療", doctor, case_prefix(p), p->number);
        } else if (!strcmp(args[3], "start") && p->status == CALLED) {
            staff_takes_patient(p);
            start_visit(p, doctor);
        } else if (!strcmp(args[3], "finish") && p->status == CONSULTING) {
            if (strcmp(args[4], "bed") && strcmp(args[4], "leave")) return "invalid";
            staff_takes_patient(p);
            finish_visit(p, doctor, !strcmp(args[4], "bed"));
        } else return "transition";
        settle();
        patient_json(out, p);
    } else if (!strcmp(op, "RELEASE") && count == 3) {
        if (!role(args[1], 'N', NURSES) && !role(args[1], 'D', 6)) return "assignment";
        struct patient *p = patient_by_id(positive(args[2]));
        if (!p || p->status != IN_BED || active_aid(p->id)) return "transition";
        staff_takes_patient(p);
        release_bed(p, args[1]);
        settle();
        patient_json(out, p);
    } else if (!strcmp(op, "SIM")) {
        const char *error = simulation_command(args, count);
        if (error) return error;
        simulation_json(out);
    } else if (!strcmp(op, "DEMO") && count == 2) {
        if (strcmp(args[1], "consult") && strcmp(args[1], "routine") &&
            strcmp(args[1], "preempt") && strcmp(args[1], "transport")) return "invalid";
        reset_demo(args[1]);
        append(out, "{\"ok\":true}");
    } else {
        return "invalid";
    }
    return NULL;
}

struct event {
    enum event_type type;
    char *line, *reply;
    bool done;
    pthread_cond_t finished;
};

#define QUEUE_SIZE 64
static struct event *queue[QUEUE_SIZE];
static size_t head, count;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t available = PTHREAD_COND_INITIALIZER;
static pthread_cond_t space = PTHREAD_COND_INITIALIZER;
static pthread_t scheduler;

void submit_event(enum event_type type, char *line, char *reply)
{
    struct event event = { .type = type, .line = line, .reply = reply };
    pthread_cond_init(&event.finished, NULL);
    pthread_mutex_lock(&mutex);
    while (count == QUEUE_SIZE) pthread_cond_wait(&space, &mutex);
    queue[(head + count++) % QUEUE_SIZE] = &event;
    pthread_cond_signal(&available);
    while (!event.done) pthread_cond_wait(&event.finished, &mutex);
    pthread_mutex_unlock(&mutex);
    pthread_cond_destroy(&event.finished);
}

static void *schedule(void *unused)
{
    (void)unused;
    for (;;) {
        pthread_mutex_lock(&mutex);
        while (!count) pthread_cond_wait(&available, &mutex);
        struct event *event = queue[head];
        head = (head + 1) % QUEUE_SIZE;
        --count;
        pthread_cond_signal(&space);
        pthread_mutex_unlock(&mutex);

        now = monotonic_ms();
        advance_sim_clock();
        if (event->type == NETWORK) {
            struct output out = { event->reply, REPLY_SIZE };
            const char *error = command(event->line, &out);
            if (error || !out.remaining)
                snprintf(event->reply, REPLY_SIZE, "{\"error\":\"%s\"}", error ? error : "capacity");
        } else if (event->type == BELL || event->type == DEMO_BELL) {
            const struct task *task = bell(event->type == BELL ? GPIO : DEMO_BUTTON);
            settle();
            if (event->reply) {
                struct output out = { event->reply, REPLY_SIZE };
                if (task) task_json(&out, task);
                else append(&out, "{\"error\":\"capacity\"}");
            }
        } else {
            check_timeouts();
            simulation_tick();
            finish_returns();
        }

        pthread_mutex_lock(&mutex);
        event->done = true;
        pthread_cond_signal(&event->finished);
        pthread_mutex_unlock(&mutex);
    }
    return NULL;
}

void core_start(int timeout_seconds, int walk_seconds)
{
    ack_timeout = timeout_seconds;
    walk_ms = walk_seconds * 1000;
    struct timespec wall;
    clock_gettime(CLOCK_REALTIME, &wall);
    snprintf(instance, sizeof(instance), "%jd-%ld", (intmax_t)wall.tv_sec, wall.tv_nsec);
    if (pthread_create(&scheduler, NULL, schedule, NULL)) {
        fputs("Unable to start scheduler\n", stderr);
        exit(EXIT_FAILURE);
    }
}

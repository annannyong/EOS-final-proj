#define _POSIX_C_SOURCE 200809L
#include "core.h"
#include "buzzer.h"
#include "congestion.h"
#include <stdatomic.h>
#include <math.h>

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
#define RESCUE_REPORTS 160
#define RESOURCE_METRICS 6
#define NURSES 9
#define ROOMS 3
#define ER_BEDS 2
#define PROCEDURES (ER_BEDS + 1)
#define CLINIC_ROOMS (ROOMS + PROCEDURES)
#define TRIAGE_STATIONS 2
#define BEDS 10
#define TROLLEYS 10
#define WAITING_BAYS 10
#define CORRIDOR_BAYS 3
#define WAITING_SEATS 20
#define CARE_EVENTS 32
#define DEFAULT_AGING_SECONDS 15
#define DEMO_WARD_LIMIT 4
#define DEMO_ROUND_SPACING_MS 5000
#define CARE_ARCHIVE 48
#define REVIEW_DELEGATION_MS 15000
#define SYMPTOMS 481
#define OWNER_SIZE 65

enum location { WAIT_A, ROOM_1, ROOM_2, ROOM_3, RESUS, SURGERY, STATION, BED_1, ENTRY = BED_1 + BEDS, TRIAGE_DESK, AMBULANCE_BAY, EXIT, SUPPORT, PARKING, ER_1, ER_2, OR_1, TR_1, TR_2, WB_1, CP_1 = WB_1 + WAITING_BAYS };
enum patient_status { TRIAGE, WAITING, CALLED, CONSULTING, WAIT_BED, IN_BED, DISCHARGED, TRIAGING, BED_RESERVED, MOVING_BED, WAIT_ER, ER_RESERVED, MOVING_ER, ER_ARRIVED,
                      RESUSCITATING, WAIT_OR, OR_RESERVED, MOVING_OR, OR_ARRIVED, OPERATING,
                      WAIT_RECOVERY, RECOVERY, ROOM_RESERVED, MOVING_ROOM, BAY_RESERVED, MOVING_BAY };
enum kind { AID, ON_SITE, ESCORT, TRIAGE_WORK, TRANSPORT, CLINICAL_SUPPORT, ROUND, NURSING_HELP, WAITING_ROUND };
enum progress { QUEUED, ASSIGNED, EN_ROUTE, ARRIVED, PICKED_UP, RETURNING, PARKING_CART, RESUMING, SUSPENDED, DONE };
enum source { MOBILE, GPIO, DEMO_BUTTON, SIMULATOR, SCENARIO, STAFF, DASHBOARD, REAPER, CONTROLLER };
enum waiting_kind { GENERAL_WAIT, ER_WAIT, OR_WAIT, WAITING_KINDS };
static const enum patient_status queue_status[] = {WAITING, WAIT_ER, WAIT_OR};

enum condition { STABLE, MILD, REVIEW, CRITICAL };
enum doctor_duty { DOCTOR_IDLE, REVIEW_ASSIGNED, REVIEW_MOVING, REVIEW_ARRIVED, REVIEW_ACTIVE, REVIEW_RETURNING };

struct care_entry {
    const char *event;
    int64_t at;
    int actor, location;
};

struct observation {
    bool active, postoperative, simulated, overdue;
    int64_t since, due, next_round, last_round_at, last_round_duration;
    int rounds, nurse;
};

struct follow_up {
    int64_t requested_at, dispatch_at, retry_at;
    int doctor, sequence, unresponsive_doctor;
    bool simulated;
};

struct doctor_work {
    enum doctor_duty duty;
    int patient, bed, lease, suspended_patient, home;
    int64_t due, remaining, assessment_at;
    bool simulated, cancel_at_arrival;
};

struct queue_wait {
    int64_t since, elapsed, entered_at;
    uint64_t order;
    bool active;
};

struct movement {
    int from, to;
    int64_t at;
    bool active, from_door, to_door, simulated;
};

struct approach {
    struct movement movement;
    int64_t elapsed;
};

struct point { double x, y; };

struct route {
    struct point points[16];
    int length;
};

struct patient {
    int id;
    int number;
    char owner[OWNER_SIZE];
    char symptoms[SYMPTOMS], display[OWNER_SIZE];
    int initial_level, sos_count, aging_count, last_boost, call_sequence, called_room;
    int64_t entered, departed;
    enum patient_status status;
    int location, destination, level, demo_after_visit, seat, trolley;
    bool needs_stretcher;
    int64_t triage_arrived_at, triage_started_at, waiting_round_due;
    bool needs_bed, needs_er, needs_surgery, simulated, ambulance, auto_managed, staff_managed;
    enum patient_status previous_care;
    bool waiting_support_requested, force_er_on_help, completed_care, demo_surgery;
    int rescue_id, demo_scenario, reception_task, reception_nurse, treatment_ms;
    bool ambulance_triaged;
    int64_t ambulance_at, due;
    struct movement movement;
    struct route stopped_path;
    struct approach previous[PREVIOUS_MOVEMENTS];
    int previous_count;
    int64_t registered, started, care_at, visit_finished, resource_wait_since;
    struct queue_wait waits[WAITING_KINDS];
    int64_t general_wait_total, emergency_requested_at, confirmed_critical_at;
    int64_t transfer_started_at, transfer_delivered_at, treatment_started_at[WAITING_KINDS];
    int64_t transfer_clock_at, transfer_duration;
    bool transfer_simulated;
    int surgery_urgency;
    bool care_simulated;
    int bed_order;
    int primary_doctor, initial_doctor, rescue_doctor, surgeon;
    enum condition condition;
    bool postop_pending, manual_rescue;
    struct observation observation;
    struct follow_up follow_up;
    struct care_entry care_history[CARE_EVENTS];
    unsigned care_count;
};

struct checkpoint {
    int from, to, trolley, origin_trolley;
    int64_t elapsed, origin_elapsed;
    bool active, transport, bedside, from_return;
};

struct task {
    enum condition demo_assessment;
    int id;
    enum kind kind;
    enum progress progress;
    int patient, location, nurse, lease;
    int patient_number, reassignments, rescue_id;
    int trolley, bed, origin, origin_trolley;
    int64_t origin_elapsed, fetch_at;
    int suspended_nurse, interrupted_by, preempted_task, suspended_trolley;
    enum progress suspended_from;
    int64_t suspended_at, remaining_ms, safe_at;
    struct checkpoint redirect, checkpoint;
    struct route approach, parking_path;
    int cart_origin, park_destination, parking_ms, approach_ms, empty_leg_ms, service_ms;
    bool parking_simulated, cancel_after_park, waiting_support, handoff;
    bool reuse_trolley, return_only, from_return, reception, claimed;
    int64_t queued_sim;
    enum source source;
    int64_t created, assigned, accepted, arrived, finished;
    int64_t route_at, arrival_at, route_elapsed, return_at, due, assigned_sim;
    int64_t round_remaining, round_spent;
    bool round_started;
    bool reminded, manual, auto_managed, delay_ack, simulated_patient, reaper_assessed;
    bool route_simulated, arrival_simulated, return_simulated;
};

struct history {
    int64_t time;
    const char *kind;
    char message[160];
};

static struct patient patients[PATIENTS];
static struct patient discharged_archive[CARE_ARCHIVE];
static unsigned archived_count;
static struct task tasks[TASKS];
static struct history history[EVENTS];
enum rescue_step { REPORTED, TASK_QUEUED, INTERRUPTED, NURSE_ARRIVED, ASSESSED, ER_HELD,
                   ER_TRANSFER, ER_CARE, OR_HELD, OR_TRANSFER, OR_CARE, POST_OP, RESOLVED, RESCUE_STEPS };

struct rescue_report {
    int id, patient, number, origin, level, priority, nurse, trolley, destination, preempted, task;
    enum source source;
    bool simulated;
    int64_t at[RESCUE_STEPS];
};
static struct rescue_report reports[RESCUE_REPORTS];
static int next_report;
static struct {
    int64_t busy[RESOURCE_METRICS], total[RESOURCE_METRICS], elapsed, last;
    int64_t room_busy[CLINIC_ROOMS], room_total[CLINIC_ROOMS];
    int64_t triage_busy[TRIAGE_STATIONS], triage_total[TRIAGE_STATIONS];
} usage;
/* Positive trolley owners are task IDs. Negative owners are patients in a bay or room. */
static int rooms[ROOMS], beds[BEDS], trolleys[TROLLEYS], procedures[PROCEDURES], waiting_bays[WAITING_BAYS];
static struct doctor_work doctor_jobs[CLINIC_ROOMS + 1];
static struct movement doctor_movement[CLINIC_ROOMS + 1];
struct care_config {
    int round_interval, round_min, round_max, observation_min, observation_max, postoperative_min, postoperative_max;
    int abnormal_rate, surgery_rate;
};
#define DEFAULT_CARE_CONFIG {30, 3, 5, 60, 120, 90, 180, 8, 5}
static struct care_config care_settings = DEFAULT_CARE_CONFIG;
static struct {
    int rounds, overdue, reviews, interruptions, resumes, repeat_er, stays[2], specialist_wait_count[2];
    int64_t round_delay, review_response, paused_room_ms, stay_duration[2], specialist_wait[2];
    int round_starts, review_arrivals;
} care_stats;
enum control_mode { AUTO, ASSISTED, MANUAL };
static const char *const modes[] = {"Auto", "Assisted", "Manual"};
struct control {
    enum control_mode mode;
    char owner[OWNER_SIZE], display[OWNER_SIZE];
    int version;
    int64_t expires;
    bool guest;
};
static struct control controls[NURSES + 1];
static bool registration_open = true, guests_open;
static int nurse_place[NURSES + 1];
static struct {
    struct movement motion;
    int trolley;
} nurse_return[NURSES + 1];
static struct checkpoint nurse_checkpoint[NURSES + 1];
static struct route nurse_access[NURSES + 1];
/* A bay remains reserved during parking and until the next nurse reaches the empty cart. */
static struct { int bay, original_task; } corridor_carts[TROLLEYS];
static int enabled_nurses = NURSES, enabled_rooms = ROOMS, enabled_er = ER_BEDS;
static int enabled_triage = TRIAGE_STATIONS, enabled_beds = BEDS, enabled_trolleys = TROLLEYS;
static void accept_task(struct task *task, bool automated);
static void pickup_patient(struct task *task, struct patient *p, bool automated);
static bool ready_for_pickup(const struct task *task, const struct patient *p);
static const struct task *active_transfer(int patient);
static void dispatch_doctors(void);
static void follow_up_tick(void);
static void cancel_follow_up(struct patient *p);
static void prioritize_procedures(void);
static void finish_returns(void);
static void fill_waiting_bays(void);
static void complete_task(struct task *task, bool automated);
static int priority(const struct task *task);
static void park_for_interruption(struct task *task);
static int rescue_eta(int nurse, const struct task *replaced, const struct task *next);
static struct route nurse_approach(int nurse, int location, bool door, int trolley);
static struct route diverted_access(const struct task *task);
static struct point trolley_point(int location);
static struct route cart_motion(const struct task *task);
static int route_eta(const struct route *route);
static struct point patient_point(const struct patient *p);
static void stop_patient_walk(struct patient *p);
static struct route approach_stopped_patient(struct route route, const struct patient *p);
static int patient_path(struct point *path, const struct patient *p, const struct movement *m, bool loaded);
static const char *configure_resources(char **args);
static struct movement support_movement[PROCEDURES];
static int history_count, revision, scene, next_case, next_task, next_lease, next_bed_order;
static int next_number = 1, ack_timeout, walk_ms, phone_registrations;
static int aging_interval = DEFAULT_AGING_SECONDS;
static struct {
    int stage, focus_patient, called_priority;
    int64_t called_wait_ms;
    bool formal, started;
    int cases[9][NURSES];
    bool prepared[9];
    int tracked_task[9];
} presentation;
static int64_t queue_clock, last_queue_tick;
static uint64_t next_queue_order;
static struct {
    bool configured, running, force_phone_help, drain;
    int phase, low_seconds, burst_seconds, burst_count, burst_spawned, burst_attempted, burst_scenario;
    int64_t scenario_at;
    int seed, initial, speed, interval, spawned;
    uint32_t rng;
    int64_t clock, last_tick, next_arrival, bed_pressure_until;
} sim;
enum reaper_mode { REAPER_MANUAL, REAPER_PATROL, REAPER_TRACKING };
static struct {
    bool visible, swinging, facing_left, revealed;
    enum reaper_mode mode;
    struct point from, to;
    int64_t move_at, move_ms, swing_at, cooldown_until, hit_until;
    int swing_ms;
    int selected, attack_target, hit_patient, patrol_step;
    uint64_t attack_event_id;
    unsigned attacks, hits, deteriorations, responded, completed, waiting;
    int64_t response_ms, summoned_at;
    char held_key, owner[33];
    enum key_source held_source;
    int64_t next_move, hold_until, event_until[3];
    const char *result, *attack_result;
} reaper;
struct reaper_entry {
    int64_t at;
    const char *kind;
    int patient, task, nurse;
    char message[160];
};
static struct reaper_entry reaper_log[EVENTS];
static unsigned reaper_log_count;
static struct key_event last_key;
static enum keypad_status keypad_status;
static uint64_t next_key_event;
static bool controller_demo;
static bool experiment_clock;
static enum { ORIGINAL, FIXED, EAT, ECT } dispatch_strategy;
static bool role_aware, route_timing;
static struct congestion congestion;
static atomic_int led_level;
static int queue_size, critical_waiting;
enum load_resource { LOAD_NURSES, LOAD_ROOMS, LOAD_ER, LOAD_BEDS, LOAD_TROLLEYS, LOAD_RESOURCES };
static struct {
    int used[LOAD_RESOURCES], enabled[LOAD_RESOURCES];
    int64_t oldest_ms, clock;
    double pressure, urgency, score;
    enum congestion_level score_level, queue_level;
} load;
static int load_queue_reference = 10, load_wait_seconds = 120;
static int64_t congestion_last, congestion_duration[3];
static int yellow_threshold = 5, red_threshold = 10, up_ms = 3000, down_ms = 5000;
static int64_t nurse_busy[NURSES + 1], reserve_routine_ms;
static unsigned nurse_assignments[NURSES + 1], cross_role;
static void update_congestion(void);
static void scheduler_tick(void);
static int attack_cooldown_ms, attack_duration_ms;
static void reset_controller(void);
static void hide_reaper(void);
static void controller_tick(void);
static void presentation_leave_stage(void);
static bool presentation_reset_safe(int scenario);
static struct point reaper_position(void);
struct statistics {
    int completed, started, responded, preempted, reassigned, resumed;
    int64_t wait_ms, response_ms, max_wait, max_response, transfer_wait;
    int visits_done, transfer_count, level_count[5];
    int64_t level_wait[5];
};

static struct statistics stats[2];
static int64_t now;
static char instance[64];
static uint64_t instance_start;
static atomic_uint generation;
static atomic_uint enqueued, processed;

static unsigned audio_group(const struct patient *p)
{
    return p && p->simulated ? BUZZER_SCENARIO(p->demo_scenario) : BUZZER_LIVE;
}

static const char *const locations[] = {
    "A", "R1", "R2", "R3", "ER", "OR", "NS", "B01", "B02", "B03", "B04", "B05",
    "B06", "B07", "B08", "B09", "B10", "ENTRY", "TRIAGE", "AMB", "EXIT", "SUP", "PARK", "ER01", "ER02", "OR01", "TR01", "TR02",
    "W01", "W02", "W03", "W04", "W05", "W06", "W07", "W08", "W09", "W10", "CP01", "CP02", "CP03"
};
static const char *const location_names[] = {
    "候診區 A", "診療室 1", "診療室 2", "診療室 3", "急救室", "手術室", "護理站",
    "B01", "B02", "B03", "B04", "B05", "B06", "B07", "B08", "B09", "B10",
    "急診入口", "檢傷區", "救護車入口", "出口", "支援待命區", "推床停放區", "急救床 ER01", "急救床 ER02", "手術室 OR01",
    "檢傷站 TR01", "檢傷站 TR02",
    "臥床候診 W01", "臥床候診 W02", "臥床候診 W03", "臥床候診 W04", "臥床候診 W05",
    "臥床候診 W06", "臥床候診 W07", "臥床候診 W08", "臥床候診 W09", "臥床候診 W10", "走廊暫放 CP01", "走廊暫放 CP02", "走廊暫放 CP03"
};
static const char *const statuses[] = {
    "triage", "waiting", "called", "consulting", "wait_bed", "bed", "discharged", "triaging", "bed_reserved", "moving_bed",
    "wait_er", "er_reserved", "moving_er", "er_arrived", "resuscitating",
    "wait_or", "or_reserved", "moving_or", "or_arrived", "surgery",
    "wait_recovery", "recovery", "room_reserved", "moving_room", "bay_reserved", "moving_bay"
};
static const char *const kinds[] = { "aid", "site", "escort", "triage", "transport", "support", "round", "nursing_help", "waiting_round" };
static const char *const kind_names[] = { "緊急評估", "現場求助", "一般帶位", "檢傷", "推床", "醫療支援", "留觀巡房", "一般護理求助", "臥床候診巡視" };
static const char *const conditions[] = {"stable", "mild", "review", "critical"};
static const char *const doctor_duties[] = {
    "idle", "follow_up_pending", "moving_to_bed", "follow_up_arrived", "follow_up", "returning"
};
static const char *const sources[] = { "mobile", "gpio", "demo_bell", "simulation", "scenario", "staff", "dashboard", "reaper", "controller" };
static const char *const progresses[] = { "queued", "assigned", "en_route", "arrived", "picked_up", "returning", "parking_cart", "resuming", "suspended", "done" };
static const int nurse_order[NURSES] = { 3, 4, 5, 1, 2, 6, 7, 8, 9 };
static const int triage_order[NURSES] = { 1, 2, 3, 4, 5, 6, 7, 8, 9 };
static const int rescue_order[NURSES] = { 6, 7, 3, 4, 5, 8, 9, 1, 2 };
static const int surgery_order[NURSES] = { 8, 7, 6, 3, 4, 5, 9, 1, 2 };
static const int round_order[NURSES] = { 9, 3, 4, 5, 8, 6, 7, 1, 2 };
static const int support_order[NURSES] = { 7, 6, 8, 3, 4, 5, 9, 1, 2 };
static const int call_order[CLINIC_ROOMS] = { ER_1, ER_2, OR_1, ROOM_2, ROOM_1, ROOM_3 };
static const int clinic_locations[CLINIC_ROOMS] = { ROOM_1, ROOM_2, ROOM_3, ER_1, ER_2, OR_1 };
static char case_prefix(const struct patient *p);

static int64_t monotonic_ms(void)
{
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static void enter_waiting(struct patient *p, enum waiting_kind kind)
{
    if (kind == GENERAL_WAIT) p->last_boost = 0;
    p->waits[kind] = (struct queue_wait){
        .since = queue_clock, .entered_at = now, .order = ++next_queue_order, .active = true
    };
}

static int64_t queue_elapsed(const struct queue_wait *wait)
{
    return wait->active ? queue_clock - wait->since : wait->elapsed;
}

static void leave_waiting(struct patient *p, enum waiting_kind kind)
{
    struct queue_wait *wait = &p->waits[kind];
    if (!wait->active) return;
    wait->elapsed = queue_elapsed(wait);
    wait->active = false;
    if (kind == GENERAL_WAIT) p->general_wait_total += wait->elapsed;
}

static int64_t total_general_wait(const struct patient *p)
{
    const struct queue_wait *wait = &p->waits[GENERAL_WAIT];
    return p->general_wait_total + (wait->active ? queue_elapsed(wait) : 0);
}

static int64_t transfer_elapsed(const struct patient *p)
{
    if (!p->transfer_started_at || p->transfer_delivered_at) return p->transfer_duration;
    return (p->transfer_simulated ? sim.clock : now) - p->transfer_clock_at;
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

static void record_reaper(const char *kind, int patient, const struct task *task, const char *format, ...)
{
    struct reaper_entry *entry = &reaper_log[reaper_log_count++ % EVENTS];
    *entry = (struct reaper_entry){.at = (int64_t)time(NULL), .kind = kind, .patient = patient,
                                  .task = task ? task->id : 0, .nurse = task ? task->nurse : 0};
    va_list args;
    va_start(args, format);
    vsnprintf(entry->message, sizeof(entry->message), format, args);
    va_end(args);
    record_event("reaper", "%s", entry->message);
}

static void care_record(struct patient *p, const char *event, int actor)
{
    p->care_history[p->care_count++ % CARE_EVENTS] = (struct care_entry){event, now, actor, p->location};
}

static void assign_doctor(struct patient *p, int doctor, const char *event)
{
    if (!p->initial_doctor) p->initial_doctor = doctor;
    if (p->primary_doctor && p->primary_doctor != doctor) care_record(p, "doctor_handoff", doctor);
    p->primary_doctor = doctor;
    care_record(p, event, doctor);
}

static int64_t care_time(bool simulated)
{
    return simulated ? sim.clock : now;
}

static int care_choice(const struct patient *p, unsigned salt, int limit)
{
    uint32_t value = (uint32_t)p->number * 2654435761u ^ (uint32_t)sim.seed ^ (salt * 2246822519u);
    value ^= value >> 13;
    return (int)(value % (unsigned)limit);
}

static bool observing(const struct patient *p)
{
    return p->status == IN_BED || p->status == RECOVERY;
}

static void start_observation(struct patient *p)
{
    bool postop = p->postop_pending;
    int min = postop ? care_settings.postoperative_min : care_settings.observation_min;
    int max = postop ? care_settings.postoperative_max : care_settings.observation_max;
    int seconds = min + care_choice(p, p->care_count, max - min + 1);
    int64_t at = care_time(p->auto_managed);
    // The demonstration specifies a longer observation order and sets shift times
    // after all four admissions. Both still use the normal ward timer.
    bool demo_ward = presentation.formal && p->demo_scenario == 7 && !presentation.started;
    if (demo_ward && seconds < 300) seconds = 300;
    if (p->auto_managed && sim.bed_pressure_until > sim.clock && seconds < 90) seconds = 90;
    p->observation = (struct observation){
        .active = true, .postoperative = postop, .simulated = p->auto_managed, .since = at,
        .due = at + seconds * INT64_C(1000),
        .next_round = at + (demo_ward ? seconds : care_settings.round_interval) * INT64_C(1000)
    };
    p->postop_pending = false;
    p->condition = STABLE;
    care_record(p, postop ? "postoperative_admitted" : "observation_admitted", p->primary_doctor);
}

static void end_observation(struct patient *p)
{
    struct observation *observation = &p->observation;
    if (!observation->active) return;
    ++care_stats.stays[observation->postoperative];
    care_stats.stay_duration[observation->postoperative] += care_time(observation->simulated) - observation->since;
    observation->due = care_time(observation->simulated);
    observation->active = false;
}

static void move_patient(struct patient *p, int from, bool from_door, int to, bool to_door)
{
    p->stopped_path.length = 0;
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

static void assign_seat(struct patient *p)
{
    bool taken[PATIENTS] = {0};
    for (int i = 0; i < PATIENTS; ++i) {
        const struct patient *other = &patients[i];
        if (other != p && other->id && other->status != DISCHARGED &&
            other->location == WAIT_A && other->seat > 0)
            taken[other->seat - 1] = true;
    }
    for (int i = 0; i < PATIENTS; ++i) {
        if (!taken[i]) {
            p->seat = i + 1;
            return;
        }
    }
}

static struct patient *new_patient(const char *owner, const char *symptoms, int location)
{
    for (int i = 0; i < PATIENTS; ++i) {
        if (patients[i].id) continue;
        patients[i] = (struct patient){
            .id = ++next_case, .number = next_number++, .registered = now,
            .resource_wait_since = queue_clock, .entered = queue_clock,
            .started = -1, .visit_finished = -1, .location = location, .destination = -1
        };
        if (location == WAIT_A) assign_seat(&patients[i]);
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

static struct task *active_patient_task(int patient, enum kind kind)
{
    struct task *task = patient_task(patient, kind);
    return task && task->progress != DONE ? task : NULL;
}

static struct task *handoff_task(int patient)
{
    for (int i = 0; i < TASKS; ++i)
        if (tasks[i].id && tasks[i].patient == patient && tasks[i].handoff && tasks[i].progress != DONE)
            return &tasks[i];
    return NULL;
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

static struct rescue_report *find_report(int id)
{
    for (int i = 0; id > 0 && i < RESCUE_REPORTS; ++i)
        if (reports[i].id == id) return &reports[i];
    return NULL;
}

static struct rescue_report *make_report(struct patient *p, int location, enum source source)
{
    struct rescue_report *slot = NULL;
    for (int i = 0; i < RESCUE_REPORTS; ++i) {
        if (!reports[i].id) {
            slot = &reports[i];
            break;
        }
        if (reports[i].at[RESOLVED] && (!slot || reports[i].id < slot->id)) slot = &reports[i];
    }
    if (!slot) return NULL;
    *slot = (struct rescue_report){.id = ++next_report, .origin = location, .source = source, .destination = -1};
    slot->at[REPORTED] = now;
    if (p) {
        slot->patient = p->id;
        slot->number = p->number;
        slot->simulated = p->simulated;
        slot->level = p->level;
        p->rescue_id = slot->id;
    }
    return slot;
}

static struct rescue_report *report_for(struct patient *p)
{
    struct rescue_report *report = find_report(p->rescue_id);
    return report && !report->at[RESOLVED] ? report : NULL;
}

static void rescue_step(struct patient *p, enum rescue_step step)
{
    struct rescue_report *report = report_for(p);
    if (report && !report->at[step]) {
        report->at[step] = now;
        report->level = p->level;
    }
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
            .created = now, .queued_sim = sim.clock, .bed = -1, .origin = STATION, .accepted = -1, .arrived = -1, .finished = -1, .source = source,
            .auto_managed = source == SIMULATOR
        };
        struct patient *p = patient_by_id(patient);
        if (urgent(kind)) {
            if (presentation.stage == 4 && (source == MOBILE || source == GPIO ||
                source == DEMO_BUTTON || source == DASHBOARD)) presentation.tracked_task[3] = slot->id;
            if (p) p->emergency_requested_at = now;
            struct rescue_report *report = p ? report_for(p) : NULL;
            if (report && p && observing(p) && report->at[POST_OP]) {
                report->at[RESOLVED] = now;
                report = NULL;
            }
            if (!report) report = make_report(p, location, source);
            if (report) {
                slot->rescue_id = report->id;
                report->task = slot->id;
                report->priority = p && p->needs_er && p->status != TRIAGE && p->status != TRIAGING ? 0 : 1;
                if (!report->at[TASK_QUEUED]) report->at[TASK_QUEUED] = now;
            }
        } else if (p) {
            struct rescue_report *report = report_for(p);
            if (report) slot->rescue_id = report->id;
        }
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

static bool in_transport(const struct patient *p)
{
    return p->status == MOVING_BED || p->status == MOVING_ER ||
           p->status == MOVING_OR || p->status == MOVING_ROOM || p->status == MOVING_BAY;
}

static bool reserved_transport(const struct patient *p)
{
    return p->status == BED_RESERVED || p->status == ER_RESERVED ||
           p->status == OR_RESERVED || p->status == ROOM_RESERVED || p->status == BAY_RESERVED;
}

static bool bay_location(int location)
{
    return location >= WB_1 && location < WB_1 + WAITING_BAYS;
}

static bool er_bed(int location)
{
    return location == ER_1 || location == ER_2;
}

static bool specialist_location(int location)
{
    return er_bed(location) || location == OR_1;
}

static int procedure_slot(int location)
{
    return location - ER_1;
}

static int doctor_location(int doctor)
{
    return clinic_locations[doctor - 1];
}

static int clinic_index(int room)
{
    return specialist_location(room) ? ROOMS + procedure_slot(room) : room - ROOM_1;
}

static bool resource_enabled(int location)
{
    if (location >= ROOM_1 && location <= ROOM_3) return location - ROOM_1 < enabled_rooms;
    if (er_bed(location)) return procedure_slot(location) < enabled_er;
    if (location >= BED_1 && location < BED_1 + BEDS) return location - BED_1 < enabled_beds;
    return true;
}

static const struct task *triage_at(int location)
{
    for (int i = 0; i < TASKS; ++i) {
        const struct task *task = &tasks[i];
        if (task->id && task->kind == TRIAGE_WORK && task->location == location &&
            task->progress != DONE) return task;
    }
    return NULL;
}

static const struct patient *triage_patient(int station)
{
    for (int i = 0; i < PATIENTS; ++i) {
        const struct patient *p = &patients[i];
        if (p->id && p->location == station && !in_transport(p) && p->status != DISCHARGED) return p;
    }
    return NULL;
}

static int free_triage(void)
{
    for (int i = 0; i < enabled_triage; ++i)
        if (!triage_at(TR_1 + i) && !triage_patient(TR_1 + i)) return TR_1 + i;
    return -1;
}

static int available_trolley(void)
{
    for (int i = 0; i < enabled_trolleys; ++i)
        if (!trolleys[i]) return i + 1;
    return 0;
}

static int transfer_approach_ms(const struct task *task)
{
    return task->approach_ms + task->empty_leg_ms;
}

static int trolley_for_task(const struct task *task, const struct patient *p)
{
    if (task->trolley && trolleys[task->trolley - 1] == task->id) return task->trolley;
    if (p && p->trolley) return trolleys[p->trolley - 1] == -p->id ? p->trolley : 0;
    int trolley = available_trolley();
    if (!trolley && priority(task) == 0) {
        for (int i = 0; i < enabled_trolleys; ++i) {
            const struct task *owner = task_by_id(trolleys[i]);
            if (corridor_carts[i].bay && owner && (owner->progress == SUSPENDED ||
                (owner->return_only && owner->progress <= ASSIGNED))) return i + 1;
        }
    }
    return trolley;
}

static void free_trolley(struct task *task)
{
    if (!task->trolley || trolleys[task->trolley - 1] != task->id) return;
    const struct patient *p = patient_by_id(task->patient);
    trolleys[task->trolley - 1] = p && p->trolley == task->trolley ? -p->id : 0;
    corridor_carts[task->trolley - 1].bay = 0;
    corridor_carts[task->trolley - 1].original_task = 0;
}

static bool primary_nurse(const struct task *task, int nurse)
{
    if (task->kind == TRIAGE_WORK) return nurse <= 2;
    if (task->kind == ROUND || task->kind == WAITING_ROUND) return nurse == 9;
    return nurse >= 3 && nurse <= 5;
}

static void assign(struct task *task, int nurse)
{
    ++nurse_assignments[nurse];
    if (priority(task) >= 3 && !primary_nurse(task, nurse)) ++cross_role;
    task->nurse = nurse;
    if (task->progress != SUSPENDED) task->claimed = false;
    task->lease = ++next_lease;
    task->assigned = now;
    task->progress = ASSIGNED;
    task->reminded = false;
    task->assigned_sim = sim.clock;
    task->due = sim.clock + 1800;
    struct rescue_report *report = find_report(task->rescue_id);
    if (report && !report->at[RESOLVED]) {
        if (urgent(task->kind) || task->kind == TRANSPORT) report->nurse = nurse;
        if (task->kind == TRANSPORT) report->trolley = task->trolley;
    }
    record("%s #%d 指派給 N%02d", kind_names[task->kind], task->id, nurse);
    if (task->source == REAPER)
        record_reaper("assigned", task->patient, task, "任務 #%d 指派給 N%02d", task->id, nurse);
}

static int priority(const struct task *task)
{
    const struct patient *p = patient_by_id(task->patient);
    if (task->return_only || task->progress == RETURNING) return 4;
    if (task->kind == CLINICAL_SUPPORT ||
        (task->kind == TRANSPORT && (specialist_location(task->bed) || (p && p->needs_er)))) return 0;
    if (urgent(task->kind)) return p && p->needs_er && p->status != TRIAGE && p->status != TRIAGING ? 0 : 1;
    if (task->kind == ROUND && p && p->observation.overdue) return 2;
    if (task->kind == TRIAGE_WORK && p && p->level > 0 && p->level <= 2) return 2;
    return task->kind == ESCORT || task->kind == WAITING_ROUND ? 4 : 3;
}

static const int *nurse_preference(const struct task *task)
{
    if (!task || task->kind == TRIAGE_WORK) return triage_order;
    if (task->kind == ROUND || task->kind == WAITING_ROUND) return round_order;
    if ((task->kind == CLINICAL_SUPPORT && task->location == OR_1) ||
        (task->kind == TRANSPORT && (task->bed == OR_1 || task->location == OR_1))) return surgery_order;
    if (task->kind == CLINICAL_SUPPORT || (task->kind == TRANSPORT && priority(task) == 0)) return support_order;
    if (urgent(task->kind)) return rescue_order;
    return nurse_order;
}

static int routine_eta(int nurse, const struct task *task)
{
    const struct patient *p = patient_by_id(task->patient);
    bool transfer = task->kind == TRANSPORT;
    int trolley = transfer ? trolley_for_task(task, p) : 0;
    bool fetch = transfer && !task->return_only && !(p && p->trolley);
    int origin = fetch ? PARKING : task->location;
    if (fetch && trolley && corridor_carts[trolley - 1].bay)
        origin = corridor_carts[trolley - 1].bay;
    bool bedside = transfer || task->kind == TRIAGE_WORK || task->kind == ROUND || task->kind == WAITING_ROUND;
    struct route route = nurse_approach(nurse, origin, !bedside, trolley);
    if (transfer && !fetch)
        route.points[route.length - 1] = trolley_point(origin);
    int eta = route_eta(&route);
    if (dispatch_strategy == EAT) return eta;
    // Routine downstream phases currently use task-wide durations.
    if (transfer) {
        if (task->return_only) return eta + walk_ms;
        bool returns_cart = task->bed != task->location &&
            (task->bed >= BED_1 && task->bed < BED_1 + BEDS);
        if (fetch && route_timing) {
            struct task leg = *task;
            leg.nurse = nurse;
            leg.trolley = trolley;
            leg.cart_origin = origin == PARKING ? 0 : origin;
            struct route empty = cart_motion(&leg);
            eta += route_eta(&empty);
        } else if (fetch) eta += walk_ms;
        return eta + (1 + returns_cart) * walk_ms + (route_timing ? 2000 : 0);
    }
    if (task->kind == TRIAGE_WORK && p)
        return (eta > walk_ms ? eta : walk_ms) + (route_timing ? 1600 : 3500);
    return eta + (task->round_remaining ? task->round_remaining : 3500);
}

static int free_nurse(int except, const struct task *task)
{
    // Only prefer the receiving crew while still physically with this patient.
    const struct patient *p = task ? patient_by_id(task->patient) : NULL;
    if (p && p->reception_nurse && p->trolley && task->location == AMBULANCE_BAY &&
        (task->kind == TRANSPORT || task->waiting_support)) {
        int n = p->reception_nurse;
        if (n <= enabled_nurses && n != except && !nurse_task(n) &&
            nurse_place[n] == AMBULANCE_BAY) return n;
    }
    const int *order = nurse_preference(task);
    int rank = task ? priority(task) : 2;
    int best = 0, fastest = INT_MAX;
    bool primary = false;
    for (int i = 0; i < NURSES; ++i) {
        int nurse = order[i];
        if (nurse == except || nurse > enabled_nurses || nurse_task(nurse)) continue;
        // Manual nurses choose routine work. Emergency, overdue and resume dispatch remain central.
        if (rank >= 3 && task->progress != SUSPENDED && controls[nurse].mode == MANUAL) continue;
        if (rank == 2 || (rank >= 3 && dispatch_strategy == ORIGINAL)) return nurse;
        if (rank >= 3 && role_aware) {
            bool preferred = primary_nurse(task, nurse);
            if (primary && !preferred) continue;
            if (!preferred || dispatch_strategy == FIXED) {
                if (!best) best = nurse;
                if (preferred) return nurse;
                continue;
            }
            if (!primary) fastest = INT_MAX;
            primary = true;
        }
        int eta = rank <= 1 ? rescue_eta(nurse, NULL, task) : routine_eta(nurse, task);
        if (eta < fastest) {
            fastest = eta;
            best = nurse;
        }
    }
    return best;
}

static int64_t travel_elapsed(const struct task *task)
{
    return (task->route_simulated ? sim.clock : now) - task->route_at;
}

static void nurse_returns_to_station(int nurse, int location, int trolley, bool automated)
{
    if (!nurse) return;
    nurse_checkpoint[nurse] = (struct checkpoint){0};
    nurse_access[nurse].length = 0;
    nurse_place[nurse] = 0;
    nurse_return[nurse].trolley = trolley;
    nurse_return[nurse].motion = (struct movement){
        .from = location, .to = STATION, .active = true,
        .at = care_time(automated), .simulated = automated
    };
}

static void remember_interruption(struct task *task, const struct task *next)
{
    task->suspended_from = task->progress;
    task->suspended_nurse = task->nurse;
    task->suspended_trolley = task->trolley;
    task->suspended_at = now;
    task->interrupted_by = next ? next->id : 0;
    task->remaining_ms = 0;
    task->checkpoint = (struct checkpoint){0};
    if (task->progress == EN_ROUTE) {
        int64_t elapsed = travel_elapsed(task);
        task->checkpoint = (struct checkpoint){
            .from = task->origin, .to = task->location, .trolley = task->trolley,
            .origin_trolley = task->origin_trolley, .origin_elapsed = task->origin_elapsed,
            .elapsed = elapsed, .active = true, .transport = task->kind == TRANSPORT && !task->reuse_trolley,
            .bedside = task->kind == ROUND || task->kind == WAITING_ROUND ||
                       task->kind == TRIAGE_WORK || task->kind == CLINICAL_SUPPORT || task->kind == TRANSPORT,
            .from_return = task->from_return
        };
        int64_t remaining = transfer_approach_ms(task) - elapsed;
        task->remaining_ms = remaining > 0 ? remaining : 0;
    } else if (task->kind == ROUND && task->progress == ARRIVED) {
        int64_t elapsed = care_time(task->arrival_simulated) - task->arrival_at;
        if (elapsed > task->round_remaining) elapsed = task->round_remaining;
        task->round_remaining -= elapsed;
        task->round_spent += elapsed;
        task->remaining_ms = task->round_remaining;
    } else if (task->kind == TRIAGE_WORK) {
        task->remaining_ms = task->due > sim.clock ? task->due - sim.clock : 0;
    }
}

static bool pushing_empty_cart(const struct task *task)
{
    return task->kind == TRANSPORT && (task->progress == RETURNING ||
        (task->progress == EN_ROUTE && !task->reuse_trolley && care_time(task->route_simulated) >= task->fetch_at &&
         !task->return_only));
}

static void recover_parked_cart(struct task *task, int bay)
{
    task->patient = task->patient_number = task->rescue_id = 0;
    task->simulated_patient = task->reuse_trolley = task->cancel_after_park = false;
    task->return_only = true;
    task->reception = false;
    task->location = task->bed = bay;
    task->progress = QUEUED;
    task->interrupted_by = 0;
    task->nurse = 0;
}

static void suspend_task(struct task *task, bool parked)
{
    int nurse = task->nurse;
    bool retained = task->trolley && corridor_carts[task->trolley - 1].bay;
    if (parked) {
        int place = task->park_destination;
        nurse_returns_to_station(nurse, place, task->trolley, task->parking_simulated);
        if (retained) {
            record_event("preempt", "T%02d 暫放於 %s｜原任務 #%d", task->trolley, locations[place], task->id);
            if (task->return_only) task->location = task->bed = place;
        }
    } else if (task->checkpoint.active) {
        nurse_checkpoint[nurse] = task->checkpoint;
        nurse_access[nurse] = diverted_access(task);
    } else if (task->progress == ARRIVED) {
        nurse_place[nurse] = task->location;
    }
    if (parked && !retained && task->return_only) {
        free_trolley(task);
        task->progress = DONE;
        task->finished = now;
        return;
    }
    if (!retained && !task->return_only) {
        free_trolley(task);
        task->trolley = 0;
    }
    task->progress = SUSPENDED;
    task->nurse = 0;
    task->lease = ++next_lease;
    task->parking_path.length = 0;
    if (parked && task->cancel_after_park) {
        if (retained) recover_parked_cart(task, task->park_destination);
        else {
            task->progress = DONE;
            task->finished = now;
        }
    }
    record_event("preempt", "%s #%d 暫停，釋出 N%02d", kind_names[task->kind], task->id, nurse);
}

static void reserve_cart_crew(struct task *task, int trolley)
{
    struct task *old_owner = task_by_id(trolleys[trolley - 1]);
    if (old_owner && old_owner != task) {
        old_owner->trolley = 0;
        if (old_owner->return_only) {
            old_owner->progress = DONE;
            old_owner->finished = now;
            old_owner->nurse = 0;
            old_owner->lease = ++next_lease;
        }
    }
    task->trolley = trolley;
    task->cart_origin = corridor_carts[trolley - 1].bay;
    const struct patient *p = patient_by_id(task->patient);
    task->reuse_trolley = p && p->trolley == trolley;
    trolleys[trolley - 1] = task->id;
}

static struct task *preemptible_task(const struct task *next, bool needs_cart)
{
    if (priority(next) > 1) return NULL;
    for (int i = 0; i < TASKS; ++i)
        if (tasks[i].progress == PARKING_CART && tasks[i].interrupted_by == next->id) return NULL;

    struct task *best = NULL;
    int fastest = INT_MAX;
    const int *order = nurse_preference(next);
    for (int i = 0; i < NURSES; ++i) {
        struct task *task = nurse_task(order[i]);
        if (!task || task->handoff || priority(task) <= priority(next)) continue;
        if (priority(task) == 1 && task->progress != ASSIGNED) continue;
        if (needs_cart && (task->kind != TRANSPORT || task->reuse_trolley || !task->trolley ||
            (task->return_only && task->progress != RETURNING && !corridor_carts[task->trolley - 1].bay))) continue;
        bool park = pushing_empty_cart(task);
        bool safe = task->progress == ASSIGNED || park ||
            (task->progress == EN_ROUTE && task->kind != TRIAGE_WORK) ||
            (task->progress == ARRIVED &&
             (task->kind == ESCORT || task->kind == ROUND || task->kind == WAITING_ROUND ||
              (task->kind == TRIAGE_WORK && care_time(task->arrival_simulated) - task->arrival_at >= 1200)));
        if (!safe) continue;
        int eta = rescue_eta(task->nurse, task, next);
        if (eta < fastest) {
            best = task;
            fastest = eta;
        }
    }
    return best;
}

static const char *dispatch_hold(const struct task *task)
{
    const struct patient *p = patient_by_id(task->patient);
    const struct task *rescue = task_by_id(task->interrupted_by);
    if (task->progress == SUSPENDED && rescue && rescue->progress != DONE) return "rescue";
    if (p && (urgent(task->kind) || task->kind == NURSING_HELP)) {
        if (in_transport(p) || (p->ambulance && !p->ambulance_triaged))
            return "safe_transfer";
        if (p->status == TRIAGING && p->destination >= TR_1) return "triage_arrival";
    }
    if (task->kind == TRANSPORT && !task->return_only && !task->reception && active_aid(task->patient))
        return "assessment";
    if (task->kind == WAITING_ROUND && (!p || !bay_location(p->location) || active_transfer(p->id))) return "transfer";
    if (task->kind == TRIAGE_WORK && task->progress != SUSPENDED && free_triage() < 0) return "triage_station";
    return NULL;
}

// The scheduler owns offers, assignments and resource locks. Manual work has
// a bounded selection window before it returns to the normal dispatch path.
static bool manual_available(void)
{
    for (int i = 1; i <= enabled_nurses; ++i)
        if (controls[i].mode == MANUAL && !nurse_task(i)) return true;
    return false;
}

static bool offer_task(const struct task *t)
{
    if (!t->id || !t->auto_managed || t->progress != QUEUED || priority(t) < 2 ||
        t->handoff || t->reception || t->interrupted_by || dispatch_hold(t)) return false;
    const struct patient *p = patient_by_id(t->patient);
    if (p && p->ambulance && t->location == AMBULANCE_BAY) return false;
    return t->kind != TRANSPORT || trolley_for_task(t, p);
}

static bool offer_triage(const struct patient *p)
{
    return p->id && p->auto_managed && p->status == TRIAGE && !p->ambulance &&
        p->due <= sim.clock && !active_aid(p->id) && free_triage() >= 0;
}

static int claim_rank(void)
{
    int best = INT_MAX;
    for (int i = 0; i < TASKS; ++i) {
        const struct task *t = &tasks[i];
        if (!t->id || t->progress != QUEUED || dispatch_hold(t)) continue;
        if (priority(t) < 2) return -1;
        if (offer_task(t) && priority(t) < best) best = priority(t);
    }
    for (int i = 0; i < PATIENTS; ++i) {
        if (!offer_triage(&patients[i])) continue;
        int rank = priority(&(struct task){.kind = TRIAGE_WORK, .patient = patients[i].id});
        if (rank < best) best = rank;
    }
    return best;
}

static bool controlled(const struct task *t)
{
    return t && t->nurse && t->progress != DONE && t->auto_managed && controls[t->nurse].mode != AUTO;
}

static void dispatch(void)
{
    for (;;) {
        struct task *queues[5] = {0};
        for (int i = 0; i < TASKS; ++i) {
            struct task *task = &tasks[i];
            if (!task->id || (task->progress != QUEUED && task->progress != SUSPENDED)) continue;
            if (dispatch_hold(task)) continue;
            if (sim.running && priority(task) >= 3 && manual_available() && sim.clock - task->queued_sim < 5000 &&
                offer_task(task)) continue;
            const struct patient *p = patient_by_id(task->patient);
            int rank = priority(task);
            if (rank > 0 && task->kind == TRANSPORT && !trolley_for_task(task, p)) continue;
            if (p && urgent(task->kind)) task->location = p->location;
            if (rank == 0 && task->kind == TRANSPORT && !trolley_for_task(task, p) &&
                !preemptible_task(task, true)) continue;
            struct task **head = &queues[rank];
            const struct patient *other = *head ? patient_by_id((*head)->patient) : NULL;
            bool earlier_round = p && other && task->kind == ROUND && (*head)->kind == ROUND &&
                (p->observation.overdue != other->observation.overdue ? p->observation.overdue :
                 p->observation.postoperative != other->observation.postoperative ? p->observation.postoperative :
                 task->id < (*head)->id);
            if (!*head || earlier_round ||
                ((task->kind != ROUND || (*head)->kind != ROUND) && task->id < (*head)->id)) *head = task;
        }
        bool dispatched = false;
        for (size_t i = 0; i < sizeof(queues) / sizeof(queues[0]); ++i) {
            struct task *next = queues[i];
            if (!next) continue;
            const struct patient *p = patient_by_id(next->patient);
            bool needs_cart = next->kind == TRANSPORT && !trolley_for_task(next, p);
            int nurse = needs_cart ? 0 : free_nurse(0, next);
            if (!nurse) {
                struct task *replaced = preemptible_task(next, needs_cart);
                if (!replaced) continue;
                nurse = replaced->nurse;
                remember_interruption(replaced, next);
                next->preempted_task = replaced->id;
                struct rescue_report *report = find_report(next->rescue_id);
                if (report) {
                    report->preempted = replaced->id;
                    report->at[INTERRUPTED] = now;
                }
                ++stats[next->source == SIMULATOR].preempted;
                if (next->source == REAPER)
                    record_reaper("preempted", next->patient, next, "緊急評估 #%d 搶占原任務 #%d", next->id, replaced->id);
                if (pushing_empty_cart(replaced)) {
                    park_for_interruption(replaced);
                    continue;
                }
                suspend_task(replaced, false);
            }
            bool resume = next->progress == SUSPENDED;
            if (next->kind == TRANSPORT) {
                int trolley = trolley_for_task(next, p);
                if (!trolley) continue;
                reserve_cart_crew(next, trolley);
            }
            assign(next, nurse);
            if (p && p->reception_nurse == nurse && nurse_place[nurse] == AMBULANCE_BAY &&
                next->reuse_trolley && next->location == AMBULANCE_BAY && next->auto_managed && !controlled(next) && !resume) {
                accept_task(next, true);
                if (ready_for_pickup(next, p)) pickup_patient(next, patient_by_id(next->patient), true);
            }
            if (resume) {
                ++stats[next->source == SIMULATOR].resumed;
                const struct task *emergency = task_by_id(next->interrupted_by);
                if (emergency && emergency->source == REAPER)
                    record_reaper("resumed", emergency->patient, next, "評估後 N%02d 恢復原任務 #%d", nurse, next->id);
                next->interrupted_by = 0;
                if (next->suspended_from != ASSIGNED) {
                    accept_task(next, next->auto_managed);
                    next->progress = RESUMING;
                    next->safe_at = next->route_at;
                }
                record_event("resume", "N%02d 恢復%s｜任務 #%d", nurse, kind_names[next->kind], next->id);
            }
            dispatched = true;
            break;
        }
        if (!dispatched) return;
    }
}

static void release_control(int nurse);

static void check_timeouts(void)
{
    dispatch();
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (!task->id || task->progress != ASSIGNED) continue;
        bool automated = task->auto_managed;
        if (automated && (!sim.running || (!controlled(task) && (!task->delay_ack || task->reassignments)))) continue;
        int64_t elapsed = automated ? sim.clock - task->assigned_sim : now - task->assigned;
        if (elapsed < ack_timeout * INT64_C(1000)) continue;
        if (!task->reminded) {
            task->reminded = true;
            record_event("timeout", "N%02d 的任務 #%d 接單逾時", task->nurse, task->id);
        }
        int replacement = free_nurse(task->nurse, task);
        if (!replacement && controlled(task)) {
            // No alternate crew. Keep the lease and let the NPC take over.
            release_control(task->nurse);
            accept_task(task, true);
        }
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
    int priority;
    int64_t elapsed;
    uint64_t order;
};

struct waiting_queue {
    struct waiting_entry entries[PATIENTS];
    int count;
};

static int compare_general(const void *left, const void *right)
{
    const struct waiting_entry *a = left, *b = right;
    if (a->priority != b->priority) return a->priority - b->priority;
    if (a->elapsed != b->elapsed) return a->elapsed > b->elapsed ? -1 : 1;
    return a->patient->id - b->patient->id;
}

static int compare_specialist(const void *left, const void *right)
{
    const struct waiting_entry *a = left, *b = right;
    if (a->priority != b->priority) return a->priority - b->priority;
    if (a->order != b->order) return a->order < b->order ? -1 : 1;
    return a->patient->id - b->patient->id;
}

static int effective_priority(int level, int64_t elapsed)
{
    if (level <= 3) return level;
    int64_t boost = elapsed / (aging_interval * INT64_C(1000));
    return boost >= level - 3 ? 3 : level - (int)boost;
}

static void track_aging(void)
{
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        if (!p->id || !p->waits[GENERAL_WAIT].active) continue;
        int rank = effective_priority(p->level, queue_elapsed(&p->waits[GENERAL_WAIT]));
        int boost = p->level - rank;
        if (boost > p->last_boost) {
            p->aging_count += boost - p->last_boost;
            record_event("aging", "%c%02d Aging｜Priority %d → %d・檢傷 %d 級",
                         case_prefix(p), p->number, p->level - p->last_boost, rank, p->level);
        }
        p->last_boost = boost;
    }
}

static bool general_candidate(const struct patient *p)
{
    return !p->needs_er && p->level >= 2;
}

static bool fixed_care_bed(const struct patient *p)
{
    return (p->location >= BED_1 && p->location < ENTRY) || specialist_location(p->location);
}

static bool priority_bay_redirect(const struct patient *p)
{
    const struct task *task = active_transfer(p->id);
    return p->needs_er && p->status == BAY_RESERVED && task && bay_location(task->bed) &&
           task->progress <= EN_ROUTE;
}

static struct waiting_queue collect_waiting(enum waiting_kind kind)
{
    struct waiting_queue queue = {0};
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        bool bay_transfer = p->status == BAY_RESERVED || p->status == MOVING_BAY;
        if (!p->id || (p->status != queue_status[kind] &&
            !(bay_transfer && p->waits[kind].active))) continue;
        if (kind == GENERAL_WAIT && !general_candidate(p)) continue;
        const struct patient *demo_visit = patient_by_id(p->demo_after_visit);
        const char *hold = active_aid(p->id) ? "aid" :
                           active_transfer(p->id) && !(kind == ER_WAIT && priority_bay_redirect(p)) ? "transfer" :
                           kind == GENERAL_WAIT && p->needs_stretcher && !p->trolley ? "stretcher_wait" :
                           active_patient_task(p->id, WAITING_ROUND) ? "waiting_round" :
                           kind == GENERAL_WAIT && p->ambulance && p->location == AMBULANCE_BAY ? "ambulance_bay" :
                           demo_visit && demo_visit->status == CONSULTING ? "demo" : NULL;
        const struct queue_wait *wait = &p->waits[kind];
        int64_t elapsed = queue_elapsed(wait);
        int priority = kind == GENERAL_WAIT ? effective_priority(p->level, elapsed) :
                       kind == ER_WAIT ? p->level : p->surgery_urgency;
        queue.entries[queue.count++] = (struct waiting_entry){p, hold, priority, elapsed, wait->order};
    }
    qsort(queue.entries, queue.count, sizeof(queue.entries[0]), kind == GENERAL_WAIT ? compare_general : compare_specialist);
    return queue;
}

static enum waiting_kind waiting_kind_for_room(int room)
{
    return er_bed(room) ? ER_WAIT : room == OR_1 ? OR_WAIT : GENERAL_WAIT;
}

static int clinic_occupant(int room)
{
    return specialist_location(room) ? procedures[procedure_slot(room)] : rooms[room - ROOM_1];
}

static void call_patient(struct patient *p, int destination)
{
    int from = p->movement.active ? p->movement.to : p->location;
    leave_waiting(p, GENERAL_WAIT);
    p->status = CALLED;
    p->destination = destination;
    p->due = sim.clock + walk_ms;
    move_patient(p, from, false, destination, true);
}

static int *occupancy(int location)
{
    if (location >= ROOM_1 && location <= ROOM_3) return &rooms[location - ROOM_1];
    if (specialist_location(location)) return &procedures[procedure_slot(location)];
    if (location >= BED_1 && location < BED_1 + BEDS) return &beds[location - BED_1];
    if (bay_location(location)) return &waiting_bays[location - WB_1];
    return NULL;
}

static const struct task *active_transfer(int patient)
{
    for (int i = 0; i < TASKS; ++i) {
        const struct task *task = &tasks[i];
        if (task->id && task->patient == patient && task->kind == TRANSPORT && !task->return_only &&
            task->progress != DONE && task->progress != RETURNING) return task;
    }
    return NULL;
}

static struct task *on_site_support(const struct patient *p)
{
    struct task *task = patient_task(p->id, CLINICAL_SUPPORT);
    return task && task->waiting_support && !task->handoff && task->progress != DONE ? task : NULL;
}

static bool ready_for_nurse_arrival(const struct task *task)
{
    if (route_timing && priority(task) >= 3 && travel_elapsed(task) < task->approach_ms) return false;
    return (task->kind != ROUND && task->kind != WAITING_ROUND && task->kind != CLINICAL_SUPPORT &&
            !task->handoff) || travel_elapsed(task) >= task->approach_ms;
}

static bool ready_for_pickup(const struct task *task, const struct patient *p)
{
    const struct task *handoff = handoff_task(p->id);
    return travel_elapsed(task) >= transfer_approach_ms(task) &&
        (task->reception || !active_aid(p->id)) && !on_site_support(p) && !p->follow_up.requested_at &&
        (!handoff || handoff->progress == ARRIVED);
}

static void movement_use_wall_clock(struct movement *motion)
{
    if (!motion->active || !motion->simulated) return;
    motion->at += now - sim.clock;
    motion->simulated = false;
}

static bool specialist_has_arrived(int room)
{
    const struct movement *motion = &support_movement[procedure_slot(room)];
    return motion->active && motion->to == room &&
           (motion->from == room || care_time(motion->simulated) - motion->at >= walk_ms);
}

static bool procedure_support_ready(const struct task *support, int room)
{
    return support && support->progress == ARRIVED && support->location == room &&
           !support->waiting_support && support->route_elapsed >= support->approach_ms;
}

static void call_specialist(int room, bool automated)
{
    struct movement *motion = &support_movement[procedure_slot(room)];
    int64_t progress = 0;
    if (motion->active) {
        int64_t elapsed = care_time(motion->simulated) - motion->at;
        if (elapsed < 0) elapsed = 0;
        if (elapsed > walk_ms) elapsed = walk_ms;
        if (motion->to == room) progress = motion->from == room ? walk_ms : elapsed;
        else if (motion->from == room) progress = walk_ms - elapsed;
    }
    *motion = (struct movement){
        .from = progress == walk_ms ? room : SUPPORT, .to = room,
        .at = care_time(automated) - progress, .active = true, .simulated = automated
    };
}

static bool reserve_transfer(struct patient *p, int destination)
{
    const struct task *existing = active_transfer(p->id);
    if (existing && !(er_bed(destination) && priority_bay_redirect(p))) return false;
    struct task *task = existing ? task_by_id(existing->id) :
        new_task(TRANSPORT, p->location, p->id, p->simulated ? SIMULATOR : STAFF);
    if (!task) return false;
    if (existing) {
        waiting_bays[task->bed - WB_1] = 0;
    } else task->auto_managed = p->auto_managed;
    task->bed = destination;
    *occupancy(destination) = p->id;
    p->destination = destination;
    if (er_bed(destination) || (bay_location(destination) && p->needs_er)) {
        struct task *support = on_site_support(p);
        if (support && support->progress <= ASSIGNED) {
            support->progress = DONE;
            support->finished = now;
            support->lease = ++next_lease;
            support->nurse = 0;
            p->waiting_support_requested = false;
        }
    }
    if (bay_location(destination)) {
        p->status = BAY_RESERVED;
        record_event("reservation", "%s 已為 %c%02d 預留", locations[destination], case_prefix(p), p->number);
        return true;
    }
    enum waiting_kind kind = waiting_kind_for_room(destination);
    if (kind != GENERAL_WAIT && p->waits[kind].active) {
        ++care_stats.specialist_wait_count[kind - ER_WAIT];
        care_stats.specialist_wait[kind - ER_WAIT] += queue_elapsed(&p->waits[kind]);
    }
    leave_waiting(p, kind);
    struct rescue_report *report = report_for(p);
    if (report) report->destination = destination;
    if (er_bed(destination)) rescue_step(p, ER_HELD);
    if (destination == OR_1) rescue_step(p, OR_HELD);
    if (specialist_location(destination)) {
        p->status = er_bed(destination) ? ER_RESERVED : OR_RESERVED;
        int slot = procedure_slot(destination);
        call_specialist(destination, p->auto_managed);
        record_event("support", "D%02d 前往%s支援｜%c%02d", ROOMS + 1 + slot,
                     location_names[destination], case_prefix(p), p->number);
    } else if (destination < BED_1) {
        p->status = ROOM_RESERVED;
    } else {
        p->status = BED_RESERVED;
    }
    record_event("reservation", "%s 已為 %c%02d 預留", locations[destination], case_prefix(p), p->number);
    return true;
}

static void call_next(void)
{
    bool has_open_room = false;
    for (int i = 0; i < CLINIC_ROOMS; ++i)
        if (resource_enabled(call_order[i]) && !clinic_occupant(call_order[i])) has_open_room = true;
    if (!has_open_room) return;

    struct waiting_queue queues[WAITING_KINDS];
    for (int kind = GENERAL_WAIT; kind < WAITING_KINDS; ++kind)
        queues[kind] = collect_waiting(kind);
    for (int i = 0; i < CLINIC_ROOMS; ++i) {
        int room = call_order[i];
        if (!resource_enabled(room) || clinic_occupant(room) ||
            doctor_jobs[clinic_index(room) + 1].duty != DOCTOR_IDLE) continue;
        if (room == OR_1 && !free_nurse(0, NULL)) continue;
        enum waiting_kind kind = waiting_kind_for_room(room);
        const struct waiting_queue *queue = &queues[kind];
        for (int j = 0; j < queue->count; ++j) {
            const struct waiting_entry *entry = &queue->entries[j];
            struct patient *p = entry->patient;
            if (entry->hold || (kind == GENERAL_WAIT && !general_candidate(p)) ||
                (p->status != queue_status[kind] &&
                !(kind == ER_WAIT && priority_bay_redirect(p)))) continue;
            if (kind == GENERAL_WAIT && p->ambulance && p->location == AMBULANCE_BAY) continue;
            if (specialist_location(room) || specialist_location(p->location) || p->trolley) {
                if (kind == GENERAL_WAIT && p->trolley && !free_nurse(0, NULL)) continue;
                if (!reserve_transfer(p, room)) continue;
                if (kind != GENERAL_WAIT || p->trolley) dispatch();
            } else {
                call_patient(p, room);
                *occupancy(room) = p->id;
            }
            if (kind == GENERAL_WAIT) {
                ++p->call_sequence;
                p->called_room = room;
                record_event("call", "%c%02d 叫號｜%s", case_prefix(p), p->number, locations[room]);
            }
            if (kind == GENERAL_WAIT && presentation.formal && presentation.started &&
                presentation.stage == 2 && !presentation.focus_patient) {
                presentation.focus_patient = p->id;
                presentation.called_priority = entry->priority;
                presentation.called_wait_ms = entry->elapsed;
            }
            break;
        }
    }
}

static void fill_beds(void)
{
    for (int i = 0; i < enabled_beds; ++i) {
        if (beds[i]) continue;
        struct patient *next = NULL;
        for (int j = 0; j < PATIENTS; ++j) {
            struct patient *p = &patients[j];
            if (p->id && (p->status == WAIT_BED || p->status == WAIT_RECOVERY) &&
                !active_aid(p->id) && !active_transfer(p->id) &&
                (!next || p->bed_order < next->bed_order)) next = p;
        }
        if (!next || !reserve_transfer(next, BED_1 + i)) return;
    }
}

static bool er_full(void)
{
    for (int i = 0; i < enabled_er; ++i)
        if (!procedures[i]) return false;
    return true;
}

static int available_bay(bool critical)
{
    for (int i = 0; i < WAITING_BAYS; ++i) {
        int index = critical ? WAITING_BAYS - 1 - i : i;
        if (!waiting_bays[index]) return WB_1 + index;
    }
    return -1;
}

static void fill_waiting_bays(void)
{
    for (;;) {
        struct patient *next = NULL;
        bool critical = false;
        enum waiting_kind kind = ER_WAIT;
        for (int queue = 0; queue < 2 && !next; ++queue) {
            kind = queue == 0 ? ER_WAIT : GENERAL_WAIT;
            if (kind == ER_WAIT && !er_full()) continue;
            if (kind == GENERAL_WAIT && !free_nurse(0, NULL)) break;
            const struct waiting_queue waiting = collect_waiting(kind);
            for (int i = 0; i < waiting.count; ++i) {
                struct patient *p = waiting.entries[i].patient;
                if (p->status != queue_status[kind] || !p->needs_stretcher ||
                    active_aid(p->id) || active_transfer(p->id)) continue;
                if (kind == ER_WAIT) {
                    if (fixed_care_bed(p) || bay_location(p->location)) continue;
                    const struct task *support = on_site_support(p);
                    if (support && support->progress > ASSIGNED) continue;
                    struct task request = {.kind = TRANSPORT, .patient = p->id, .location = p->location,
                                           .bed = WB_1};
                    bool needs_cart = !trolley_for_task(&request, p);
                    if ((needs_cart || !free_nurse(0, &request)) &&
                        !preemptible_task(&request, needs_cart)) continue;
                } else if (on_site_support(p) ||
                           (p->trolley ? p->location != AMBULANCE_BAY : !available_trolley())) {
                    continue;
                }
                next = p;
                critical = kind == ER_WAIT;
                break;
            }
        }
        int bay = available_bay(critical);
        if (!next || bay < 0 || !reserve_transfer(next, bay)) return;
        dispatch();
    }
}

static void ensure_clinical_support(void)
{
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        if (!p->id) continue;
        if ((p->status == ER_ARRIVED || p->status == OR_ARRIVED) &&
            (!patient_task(p->id, CLINICAL_SUPPORT) ||
             patient_task(p->id, CLINICAL_SUPPORT)->progress == DONE)) {
            struct task *task = new_task(CLINICAL_SUPPORT, p->location, p->id, p->simulated ? SIMULATOR : STAFF);
            if (task) task->auto_managed = p->auto_managed;
        }
    }
}

static void ensure_waiting_support(void)
{
    if (!er_full()) return;
    const struct waiting_queue queue = collect_waiting(ER_WAIT);
    for (int i = 0; i < queue.count; ++i) {
        struct patient *p = queue.entries[i].patient;
        if (p->status != WAIT_ER || p->waiting_support_requested || queue.entries[i].hold ||
            handoff_task(p->id)) continue;
        struct task *task = new_task(CLINICAL_SUPPORT, p->location, p->id, p->simulated ? SIMULATOR : STAFF);
        if (!task) return;
        task->auto_managed = p->auto_managed;
        task->waiting_support = true;
        p->waiting_support_requested = true;
    }
}

static void ensure_ambulance_reception(void)
{
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        if (!p->id || !p->ambulance || p->ambulance_triaged || p->status != TRIAGE) continue;
        struct task *reception = task_by_id(p->reception_task);
        if (!reception) {
            reception = new_task(TRANSPORT, AMBULANCE_BAY, p->id, SIMULATOR);
            if (!reception) return;
            reception->reception = true;
            reception->bed = AMBULANCE_BAY;
            p->reception_task = reception->id;
        }
        // The ambulance stretcher remains available at the bay. Send clinical support
        // independently when a critical patient cannot get a hospital trolley yet.
        if (p->level == 1 && reception->progress == QUEUED && !trolley_for_task(reception, p) &&
            !preemptible_task(reception, true) && !p->waiting_support_requested) {
            struct task *support = new_task(CLINICAL_SUPPORT, AMBULANCE_BAY, p->id, SIMULATOR);
            if (!support) return;
            support->waiting_support = true;
            p->waiting_support_requested = true;
        }
    }
}

static void settle(void)
{
    ensure_ambulance_reception();
    prioritize_procedures();
    dispatch_doctors();
    ensure_clinical_support();
    dispatch();
    call_next();
    ensure_clinical_support();
    dispatch();
    fill_beds();
    dispatch();
    fill_waiting_bays();
    ensure_waiting_support();
    dispatch();
}

static struct task *bell(enum source source)
{
    record_event(source == GPIO ? "gpio" : "demo", "%s｜候診區 A 按鈴",
                 source == GPIO ? "GPIO" : "模擬按鈴");
    for (int i = 0; i < TASKS; ++i) {
        if (tasks[i].id && tasks[i].kind == ON_SITE && tasks[i].progress != DONE &&
            !tasks[i].patient) {
            if (source == GPIO) {
                tasks[i].source = GPIO;
                struct rescue_report *report = find_report(tasks[i].rescue_id);
                if (report) report->source = GPIO;
            }
            return &tasks[i];
        }
    }
    // During the live drill the bell is beside the actual waiting case.
    struct patient *target = presentation.formal && presentation.stage == 4 && presentation.started ?
        patient_by_id(presentation.focus_patient) : NULL;
    if (target && (target->location != WAIT_A || target->status != WAITING)) target = NULL;
    if (target && active_aid(target->id)) return active_aid(target->id);
    struct task *task = new_task(ON_SITE, WAIT_A, target ? target->id : 0, source);
    if (task && target) task->auto_managed = target->auto_managed;
    if (task) buzzer_submit(source == GPIO ? BUZZER_GPIO : BUZZER_DEMO, task->id,
                            source == GPIO ? BUZZER_LIVE : BUZZER_SCENARIO(presentation.stage));
    return task;
}

static void require_rescue(struct patient *p, bool automated)
{
    p->needs_stretcher = true;
    if (p->waits[ER_WAIT].active) {
        if (!automated) p->manual_rescue = true;
        return;
    }
    if (p->status == ER_RESERVED || p->status == MOVING_ER ||
        p->status == ER_ARRIVED || p->status == RESUSCITATING ||
        p->status == WAIT_OR || p->status == OR_RESERVED || p->status == MOVING_OR ||
        p->status == OR_ARRIVED || p->status == OPERATING || in_transport(p)) return;
    p->manual_rescue = !automated;
    struct rescue_report *report = report_for(p);
    if (report && p->observation.active && report->at[POST_OP]) {
        report->at[RESOLVED] = now;
        report = NULL;
    }
    if (!report) report = make_report(p, p->location, p->simulated ? SIMULATOR : STAFF);
    if (report) report->priority = 0;
    rescue_step(p, ASSESSED);
    p->previous_care = p->status;
    p->condition = CRITICAL;
    stop_patient_walk(p);
    if (p->observation.active) {
        buzzer_submit(BUZZER_OBSERVATION, p->id, audio_group(p));
        ++care_stats.repeat_er;
        care_record(p, "repeat_rescue", p->primary_doctor);
        if (p->primary_doctor)
            record_event("care", "D%02d 已收到 %c%02d 留觀危急通知", p->primary_doctor, case_prefix(p), p->number);
    }
    cancel_follow_up(p);
    p->waiting_support_requested = false;
    if (p->status == CALLED && p->destination >= ROOM_1 && p->destination <= ROOM_3 &&
        p->location != p->destination)
        *occupancy(p->destination) = 0;
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (!task->id || task->patient != p->id || task->progress == DONE || task->handoff) continue;
        if (task->kind == TRANSPORT && task->progress != RETURNING) {
            int *reservation = occupancy(task->bed);
            if (reservation && task->bed != p->location && *reservation == p->id) *reservation = 0;
            if (pushing_empty_cart(task)) {
                remember_interruption(task, NULL);
                task->cancel_after_park = true;
                park_for_interruption(task);
            } else if (task->progress == PARKING_CART) {
                task->cancel_after_park = true;
            } else {
                if (task->progress == EN_ROUTE) {
                    remember_interruption(task, NULL);
                    nurse_checkpoint[task->nurse] = task->checkpoint;
                    nurse_access[task->nurse] = diverted_access(task);
                }
                if (task->trolley && corridor_carts[task->trolley - 1].bay) {
                    recover_parked_cart(task, corridor_carts[task->trolley - 1].bay);
                    task->nurse = 0;
                    task->lease = ++next_lease;
                    continue;
                }
                free_trolley(task);
                task->trolley = 0;
                task->progress = DONE;
                task->finished = now;
                task->lease = ++next_lease;
            }
        } else if (task->kind == TRIAGE_WORK && p->status == TRIAGING) {
            task->progress = DONE;
            task->finished = now;
            task->lease = ++next_lease;
        } else if (task->kind == ROUND || task->kind == WAITING_ROUND || task->kind == NURSING_HELP) {
            complete_task(task, task->auto_managed);
            task->lease = ++next_lease;
        }
    }
    leave_waiting(p, GENERAL_WAIT);
    p->status = WAIT_ER;
    p->confirmed_critical_at = now;
    enter_waiting(p, ER_WAIT);
    p->destination = -1;
    record_event("rescue", "%c%02d 確認需要急救｜等待急救床", case_prefix(p), p->number);
}

static void triage(struct patient *p, int level, bool bed, bool er, bool automated)
{
    bool needs_er = level == 1 || (level == 2 && er);
    if (!needs_er && p->needs_er && p->status != TRIAGE && p->status != TRIAGING) return;
    if (!p->initial_level) p->initial_level = level;
    p->level = level;
    p->needs_bed = bed;
    p->needs_er = needs_er;
    if (p->status == TRIAGE && !p->needs_er) {
        p->status = WAITING;
        enter_waiting(p, GENERAL_WAIT);
        if (!p->needs_stretcher) {
            int origin = p->location;
            assign_seat(p);
            if (origin != WAIT_A) move_patient(p, origin, false, WAIT_A, false);
            p->location = WAIT_A;
        }
    }
    record("%c%02d 檢傷更新為第 %d 級", p->simulated ? 'S' : 'P', p->number, level);
    if (p->needs_er) require_rescue(p, automated);
}

static void clear_hospital(void)
{
    buzzer_cancel(~0u);
    memset(patients, 0, sizeof(patients));
    memset(tasks, 0, sizeof(tasks));
    memset(doctor_jobs, 0, sizeof(doctor_jobs));
    memset(doctor_movement, 0, sizeof(doctor_movement));
    memset(&care_stats, 0, sizeof(care_stats));
    memset(discharged_archive, 0, sizeof(discharged_archive));
    archived_count = 0;
    memset(rooms, 0, sizeof(rooms));
    memset(beds, 0, sizeof(beds));
    memset(waiting_bays, 0, sizeof(waiting_bays));
    memset(trolleys, 0, sizeof(trolleys));
    memset(corridor_carts, 0, sizeof(corridor_carts));
    memset(nurse_return, 0, sizeof(nurse_return));
    memset(nurse_place, 0, sizeof(nurse_place));
    memset(controls, 0, sizeof(controls));
    memset(nurse_checkpoint, 0, sizeof(nurse_checkpoint));
    memset(nurse_access, 0, sizeof(nurse_access));
    memset(history, 0, sizeof(history));
    history_count = 0;
    reset_controller();
    memset(procedures, 0, sizeof(procedures));
    memset(support_movement, 0, sizeof(support_movement));
    memset(&sim, 0, sizeof(sim));
    congestion = (struct congestion){0};
    congestion_last = queue_clock;
    memset(congestion_duration, 0, sizeof(congestion_duration));
    atomic_store(&led_level, GREEN);
    memset(&stats, 0, sizeof(stats));
    memset(reports, 0, sizeof(reports));
    memset(&usage, 0, sizeof(usage));
    memset(nurse_busy, 0, sizeof(nurse_busy));
    memset(nurse_assignments, 0, sizeof(nurse_assignments));
    reserve_routine_ms = cross_role = 0;
    ++scene;
    phone_registrations = 0;
}

static void system_reset(bool defaults)
{
    clear_hospital();
    memset(&presentation, 0, sizeof(presentation));
    queue_clock = congestion_last = 0;
    last_queue_tick = now;
    queue_size = critical_waiting = 0;
    next_number = 1;
    unsigned epoch = atomic_fetch_add(&generation, 1) + 1;
    snprintf(instance, sizeof(instance), "%" PRIu64 "-%u", instance_start, epoch);
    if (defaults) {
        registration_open = true;
        guests_open = false;
        enabled_nurses = NURSES;
        enabled_rooms = ROOMS;
        enabled_er = ER_BEDS;
        enabled_triage = TRIAGE_STATIONS;
        enabled_beds = BEDS;
        enabled_trolleys = TROLLEYS;
        aging_interval = DEFAULT_AGING_SECONDS;
        care_settings = (struct care_config)DEFAULT_CARE_CONFIG;
    }
    update_congestion();
    ++revision;
}

static void reset_demo(const char *preset)
{
    clear_hospital();
    enabled_nurses = NURSES;
    enabled_rooms = ROOMS;
    enabled_er = ER_BEDS;
    enabled_triage = TRIAGE_STATIONS;
    enabled_beds = BEDS;
    enabled_trolleys = TROLLEYS;
    next_number = 7;
    record("已載入展示場景");
    if (!strcmp(preset, "routine") || !strcmp(preset, "transport")) return;
    if (!strcmp(preset, "consult")) {
        next_number = 6;
        struct patient *waiting = new_patient("@waiting", "展示用候診病患", WAIT_A);
        waiting->status = WAITING;
        enter_waiting(waiting, GENERAL_WAIT);
        waiting->level = 4;
        next_number = 8;
        struct patient *p = new_patient("@p08", "展示用診療案件", ROOM_2);
        p->status = CONSULTING;
        p->level = 3;
        p->started = p->care_at = now;
        p->treatment_started_at[GENERAL_WAIT] = now;
        assign_doctor(p, 2, "consultation");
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

static void record_wait(struct patient *p)
{
    struct statistics *stat = &stats[p->simulated];
    int64_t wait = total_general_wait(p);
    ++stat->started;
    stat->wait_ms += wait;
    if (wait > stat->max_wait) stat->max_wait = wait;
    if (p->level >= 1 && p->level <= 5) {
        ++stat->level_count[p->level - 1];
        stat->level_wait[p->level - 1] += wait;
    }
}

static void record_care_complete(struct patient *p)
{
    if (p->completed_care) return;
    p->completed_care = true;
    ++stats[p->simulated].visits_done;
}

static void start_care_clock(struct patient *p)
{
    if (p->started < 0) p->started = now;
    p->care_simulated = p->auto_managed;
    p->care_at = p->care_simulated ? sim.clock : now;
    p->visit_finished = -1;
}

static int64_t care_elapsed(const struct patient *p)
{
    if (p->visit_finished >= 0) return p->visit_finished;
    return (p->care_simulated ? sim.clock : now) - p->care_at;
}

static bool start_visit(struct patient *p, int doctor)
{
    if (p->status != CALLED || doctor_jobs[doctor].duty != DOCTOR_IDLE) return false;
    p->status = CONSULTING;
    p->location = p->destination;
    p->destination = -1;
    assign_doctor(p, doctor, "consultation");
    if (!p->treatment_started_at[GENERAL_WAIT]) {
        record_wait(p);
        p->treatment_started_at[GENERAL_WAIT] = now;
    }
    start_care_clock(p);
    p->due = sim.clock + (p->treatment_ms ? p->treatment_ms : 10000 + walk_ms);
    if (!p->trolley) move_patient(p, p->location, true, p->location, false);
    record("D%02d 開始診療 %c%02d", doctor, case_prefix(p), p->number);
    return true;
}

static void discharge(struct patient *p, int from)
{
    care_record(p, "discharged", p->primary_doctor);
    p->status = DISCHARGED;
    p->departed = queue_clock;
    rescue_step(p, RESOLVED);
    move_patient(p, from, false, EXIT, false);
    p->due = sim.clock + 30000 + walk_ms;
    ++stats[p->simulated].completed;
}

static void release_room(struct patient *p)
{
    int *place = occupancy(p->location);
    if (!place || *place != p->id) return;
    *place = 0;
    if (specialist_location(p->location)) {
        int slot = procedure_slot(p->location);
        bool automated = p->auto_managed && sim.running;
        support_movement[slot] = (struct movement){
            .from = p->location, .to = SUPPORT, .active = true, .simulated = automated,
            .at = care_time(automated)
        };
    }
}

static bool queue_trolley_return(struct patient *p)
{
    if (!p->trolley) return true;
    struct task *task = new_task(TRANSPORT, p->location, 0, p->simulated ? SIMULATOR : STAFF);
    if (!task) return false;
    task->trolley = p->trolley;
    task->bed = p->location;
    task->return_only = true;
    task->auto_managed = p->auto_managed;
    trolleys[task->trolley - 1] = task->id;
    p->trolley = 0;
    return true;
}

static bool finish_visit(struct patient *p, int doctor, bool bed)
{
    const struct task *aid = active_aid(p->id);
    if (p->status != CONSULTING || doctor_jobs[doctor].duty != DOCTOR_IDLE || (aid && aid->demo_assessment != STABLE))
        return false;
    if (!bed && !queue_trolley_return(p)) return false;
    p->visit_finished = care_elapsed(p);
    record_care_complete(p);
    if (bed) {
        p->status = WAIT_BED;
        p->resource_wait_since = queue_clock;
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
    if (!observing(p) || active_aid(p->id) || p->follow_up.requested_at ||
        (p->condition != STABLE) || active_transfer(p->id) || active_patient_task(p->id, NURSING_HELP)) return false;
    struct task *round = active_patient_task(p->id, ROUND);
    if (round && round->progress > ASSIGNED && round->progress != SUSPENDED) return false;
    if (round) complete_task(round, round->auto_managed);
    care_record(p, "discharge_review", p->primary_doctor);
    end_observation(p);
    beds[p->location - BED_1] = 0;
    discharge(p, p->location);
    record("%s 釋出 %s｜%c%02d 離院", role_name, locations[p->location], case_prefix(p), p->number);
    return true;
}

static void accept_task(struct task *task, bool automated)
{
    int nurse = task->nurse;
    bool fetch = task->kind == TRANSPORT && !task->reuse_trolley && !task->return_only;
    bool bedside = task->kind == ROUND || task->kind == WAITING_ROUND || task->kind == CLINICAL_SUPPORT ||
                   task->kind == TRIAGE_WORK || task->kind == TRANSPORT;
    int destination = fetch ? (task->cart_origin ? task->cart_origin : PARKING) : task->location;
    task->approach = nurse_approach(nurse, destination, !bedside, task->trolley);
    const struct patient *p = patient_by_id(task->patient);
    if (!fetch && p && p->stopped_path.length && !task->return_only)
        task->approach = approach_stopped_patient(task->approach, p);
    if (task->kind == TRANSPORT && !fetch && (!p || !p->stopped_path.length))
        task->approach.points[task->approach.length - 1] = trolley_point(destination);
    const struct movement *returning = &nurse_return[nurse].motion;
    task->redirect = nurse_checkpoint[nurse];
    task->origin = nurse_place[nurse] ? nurse_place[nurse] : STATION;
    task->origin_trolley = 0;
    task->origin_elapsed = 0;
    task->from_return = false;
    int64_t elapsed = care_time(returning->simulated) - returning->at;
    if (!task->redirect.active && returning->active && elapsed >= 0 && elapsed < walk_ms) {
        task->origin = returning->from;
        task->origin_trolley = nurse_return[nurse].trolley;
        task->origin_elapsed = elapsed;
        task->from_return = true;
    }
    nurse_return[nurse].motion = (struct movement){0};
    nurse_place[nurse] = 0;
    nurse_checkpoint[nurse] = (struct checkpoint){0};
    nurse_access[nurse].length = 0;
    task->progress = EN_ROUTE;
    task->accepted = now;
    task->route_simulated = automated;
    task->route_at = automated ? sim.clock : now;
    int rank = priority(task);
    bool geometric = rank <= 1 || (route_timing && rank >= 3);
    task->approach_ms = geometric ? route_eta(&task->approach) : walk_ms;
    if (task->reuse_trolley && task->location == AMBULANCE_BAY && task->origin == AMBULANCE_BAY &&
        !task->from_return && !task->redirect.active) task->approach_ms = 0;
    task->empty_leg_ms = 0;
    if (fetch) {
        struct route path = cart_motion(task);
        task->empty_leg_ms = geometric ? route_eta(&path) : walk_ms;
    }
    task->fetch_at = task->route_at + (fetch ? task->approach_ms : 0);
    task->due = sim.clock + transfer_approach_ms(task) + 1000;
    if (task->kind == TRIAGE_WORK && task->suspended_from != ARRIVED) {
        struct patient *p = patient_by_id(task->patient);
        if (p && p->status == TRIAGING && !p->triage_started_at) {
            p->destination = task->location;
            move_patient(p, p->location, false, task->location, false);
            record("檢傷叫號 %c%02d｜N%02d 與病患前往 %s", case_prefix(p), p->number, nurse, locations[task->location]);
        }
    }
    record("N%02d 已接單並出發｜任務 #%d", task->nurse, task->id);
}

static void arrive_task(struct task *task, bool automated)
{
    task->progress = ARRIVED;
    if (task->source == REAPER && task->arrived < 0) {
        ++reaper.responded;
        reaper.response_ms += now - task->created;
        record_reaper("arrived", task->patient, task, "N%02d 抵達｜任務 #%d", task->nurse, task->id);
    }
    task->arrived = now;
    task->route_elapsed = (task->route_simulated ? sim.clock : now) - task->route_at;
    task->arrival_simulated = automated;
    task->arrival_at = automated ? sim.clock : now;
    task->due = sim.clock + (task->service_ms ? task->service_ms : 3500);
    if (task->kind == ROUND) {
        struct patient *p = patient_by_id(task->patient);
        if (!task->round_started) {
            int seconds = care_settings.round_min + care_choice(p, (unsigned)p->observation.rounds,
                              care_settings.round_max - care_settings.round_min + 1);
            task->round_remaining = seconds * INT64_C(1000);
            task->round_started = true;
            int64_t delay = care_time(p->observation.simulated) - p->observation.next_round;
            ++care_stats.round_starts;
            if (delay > 0) care_stats.round_delay += delay;
            care_record(p, "round_started", -task->nurse);
        }
        task->due = sim.clock + task->round_remaining;
    }
    if (urgent(task->kind)) {
        struct statistics *stat = &stats[task->source == SIMULATOR];
        int64_t response = now - task->created;
        ++stat->responded;
        stat->response_ms += response;
        if (response > stat->max_response) stat->max_response = response;
        struct rescue_report *report = find_report(task->rescue_id);
        if (report && !report->at[NURSE_ARRIVED]) report->at[NURSE_ARRIVED] = now;
    }
    record("N%02d 已確認抵達%s｜任務 #%d",
           task->nurse, location_names[task->location], task->id);
}

static void reaper_assessment_completed(struct task *task)
{
    if (task->source != REAPER || task->reaper_assessed) return;
    task->reaper_assessed = true;
    if (reaper.waiting) --reaper.waiting;
    ++reaper.completed;
    record_reaper("assessed", task->patient, task, "N%02d 完成評估｜任務 #%d", task->nurse, task->id);
}

static void complete_task(struct task *task, bool automated)
{
    if (task->progress == ARRIVED) {
        if (task->reception) nurse_place[task->nurse] = AMBULANCE_BAY;
        else nurse_returns_to_station(task->nurse, task->location, 0, automated);
    }
    task->progress = DONE;
    task->finished = now;
    reaper_assessment_completed(task);
    if (urgent(task->kind)) {
        struct rescue_report *report = find_report(task->rescue_id);
        const struct patient *p = patient_by_id(task->patient);
        if (report) {
            if (!report->at[ASSESSED]) report->at[ASSESSED] = now;
            if (p) report->level = p->level;
            if (!report->at[ER_HELD] && (!p || !p->needs_er)) report->at[RESOLVED] = now;
        }
    }
    task->return_simulated = automated;
    task->return_at = automated ? sim.clock : now;
    record("N%02d 完成%s｜任務 #%d", task->nurse, kind_names[task->kind], task->id);
}

static void request_follow_up(struct patient *p, bool automated)
{
    if (p->follow_up.requested_at) return;
    p->condition = REVIEW;
    p->follow_up = (struct follow_up){
        .requested_at = now, .dispatch_at = care_time(automated),
        .simulated = automated, .sequence = ++next_task
    };
    care_record(p, "follow_up_requested", p->primary_doctor);
    record_event("care", "%c%02d 需要醫師複診", case_prefix(p), p->number);
}

static enum condition assess_observation(const struct patient *p)
{
    unsigned seed = (unsigned)p->observation.rounds + p->care_count;
    int severity = care_choice(p, seed, 100);
    if (severity >= care_settings.abnormal_rate) return STABLE;
    return severity % 5 == 0 ? CRITICAL : severity % 2 ? REVIEW : MILD;
}

static void finish_observation_check(struct task *task, struct patient *p, enum condition condition, bool automated)
{
    if (task->kind == ROUND) {
        struct observation *observation = &p->observation;
        ++observation->rounds;
        observation->nurse = task->nurse;
        ++care_stats.rounds;
        observation->last_round_at = now;
        observation->last_round_duration = task->round_spent + care_time(task->arrival_simulated) - task->arrival_at;
        observation->next_round = care_time(observation->simulated) + care_settings.round_interval * INT64_C(1000);
        observation->overdue = false;
    }
    static const char *const results[] = {"assessment_stable", "assessment_mild", "assessment_review", "assessment_critical"};
    care_record(p, results[condition], -task->nurse);
    if (condition == CRITICAL) {
        reaper_assessment_completed(task);
        task->kind = CLINICAL_SUPPORT;
        task->handoff = true;
        triage(p, 1, true, true, automated);
        return;
    }
    if (condition == REVIEW) request_follow_up(p, automated && p->auto_managed);
    else if (!p->follow_up.requested_at) p->condition = condition;
    if (condition == MILD) {
        int64_t target = care_time(p->observation.simulated) + care_settings.round_interval * INT64_C(1000);
        if (p->observation.due < target) p->observation.due = target;
    }
    complete_task(task, automated);
}

static void finish_waiting_round(struct task *task, struct patient *p, bool critical, bool automated)
{
    p->waiting_round_due = care_time(p->auto_managed) + care_settings.round_interval * INT64_C(1000);
    care_record(p, critical ? "assessment_critical" : "assessment_stable", -task->nurse);
    if (critical) {
        task->kind = CLINICAL_SUPPORT;
        task->handoff = true;
        triage(p, 1, p->needs_bed, true, automated);
    } else complete_task(task, automated);
}

static void observation_tick(void)
{
    for (int i = 0; i < BEDS; ++i) {
        struct patient *p = patient_by_id(beds[i]);
        if (!p || !observing(p) || !p->observation.active) continue;
        struct observation *observation = &p->observation;
        if (observation->simulated && !sim.running) continue;
        int64_t at = care_time(observation->simulated);
        if (p->auto_managed && at >= observation->due && release_bed(p, "模擬出院評估")) continue;
        // Dispatch before the target to account for both accepting and walking to the bed.
        if (at + walk_ms + 2000 < observation->next_round) continue;
        struct task *round = active_patient_task(p->id, ROUND);
        if (round && round->progress == ARRIVED) continue;
        if (!observation->overdue && at >= observation->next_round) {
            observation->overdue = true;
            ++care_stats.overdue;
            record_event("care", "%c%02d %s 巡房逾時", case_prefix(p), p->number, locations[p->location]);
        }
        if (!round && !active_aid(p->id) && !active_patient_task(p->id, NURSING_HELP)) {
            round = new_task(ROUND, p->location, p->id, p->simulated ? SIMULATOR : STAFF);
            if (round) round->auto_managed = p->auto_managed;
        }
    }
    for (int i = 0; i < WAITING_BAYS; ++i) {
        struct patient *p = patient_by_id(waiting_bays[i]);
        if (!p || p->location != WB_1 + i || p->status != WAITING || active_aid(p->id) ||
            active_transfer(p->id) || active_patient_task(p->id, WAITING_ROUND) ||
            (p->auto_managed && !sim.running) || care_time(p->auto_managed) < p->waiting_round_due) continue;
        struct task *task = new_task(WAITING_ROUND, p->location, p->id, p->simulated ? SIMULATOR : STAFF);
        if (task) task->auto_managed = p->auto_managed;
    }
}

static bool start_procedure(struct patient *p)
{
    if (!specialist_location(p->location)) return false;
    bool er = er_bed(p->location);
    int doctor = ROOMS + procedure_slot(p->location) + 1;
    if (p->status != (er ? ER_ARRIVED : OR_ARRIVED) || doctor_jobs[doctor].duty != DOCTOR_IDLE) return false;
    struct task *support = patient_task(p->id, CLINICAL_SUPPORT);
    if (!specialist_has_arrived(p->location) || !procedure_support_ready(support, p->location))
        return false;
    p->status = er ? RESUSCITATING : OPERATING;
    if (er) p->rescue_doctor = doctor;
    else p->surgeon = doctor;
    assign_doctor(p, doctor, er ? "resuscitation" : "surgery");
    enum waiting_kind kind = er ? ER_WAIT : OR_WAIT;
    if (!p->treatment_started_at[kind]) p->treatment_started_at[kind] = now;
    rescue_step(p, er ? ER_CARE : OR_CARE);
    start_care_clock(p);
    p->due = sim.clock + (er && p->treatment_ms ? p->treatment_ms : er ? 8000 : 10000);
    record_event(er ? "resuscitation" : "surgery", "D%02d 開始%s｜%c%02d・N%02d",
                 ROOMS + procedure_slot(p->location) + 1, er ? "急救" : "手術",
                 case_prefix(p), p->number, support->nurse);
    return true;
}

static bool finish_procedure(struct patient *p, const char *outcome, int surgery_urgency)
{
    bool er = p->status == RESUSCITATING;
    if (!er && p->status != OPERATING) return false;
    if ((!er && strcmp(outcome, "bed")) ||
        (er && strcmp(outcome, "bed") && strcmp(outcome, "leave") &&
         strcmp(outcome, "resume") && strcmp(outcome, "surgery"))) return false;
    struct task *support = patient_task(p->id, CLINICAL_SUPPORT);
    if (!support || support->progress != ARRIVED) return false;
    complete_task(support, p->auto_managed);
    p->visit_finished = care_elapsed(p);
    record_care_complete(p);
    p->needs_er = false;
    p->condition = STABLE;
    if (!strcmp(outcome, "leave")) {
        release_room(p);
        discharge(p, p->location);
    } else if (!strcmp(outcome, "resume")) {
        if (p->level <= 2) p->level = 3;
        care_record(p, "reassessment", p->primary_doctor);
        p->status = WAITING;
        enter_waiting(p, GENERAL_WAIT);
    } else if (!strcmp(outcome, "surgery")) {
        p->needs_surgery = true;
        p->surgery_urgency = surgery_urgency;
        p->status = WAIT_OR;
        enter_waiting(p, OR_WAIT);
    } else {
        p->status = er ? WAIT_BED : WAIT_RECOVERY;
        p->resource_wait_since = queue_clock;
        p->postop_pending = !er;
        p->needs_bed = true;
        p->bed_order = ++next_bed_order;
    }
    record_event(er ? "resuscitation" : "surgery", "%c%02d 完成%s｜%s", case_prefix(p),
                 p->number, er ? "急救" : "手術", statuses[p->status]);
    return true;
}

static bool doctor_can_review(int doctor)
{
    int room = doctor_location(doctor);
    if (!resource_enabled(room) || doctor_jobs[doctor].duty != DOCTOR_IDLE) return false;
    const struct patient *occupant = patient_by_id(clinic_occupant(room));
    if (doctor > ROOMS) {
        const struct movement *motion = &support_movement[procedure_slot(room)];
        if (motion->active && care_time(motion->simulated) - motion->at < walk_ms) return false;
        return !occupant && !collect_waiting(waiting_kind_for_room(room)).count;
    }
    // A trolley call past the dispatch point cannot be cancelled by a bedside review.
    return !occupant || (occupant->status != CONSULTING && occupant->status != ROOM_RESERVED &&
                         occupant->status != MOVING_ROOM && !(occupant->status == CALLED && occupant->trolley));
}

static bool review_assignment_allowed(const struct patient *p, int doctor)
{
    const struct follow_up *review = &p->follow_up;
    if (review->unresponsive_doctor == doctor && now < review->retry_at) return false;
    return p->primary_doctor == doctor || review->unresponsive_doctor ||
           care_time(review->simulated) - review->dispatch_at >= REVIEW_DELEGATION_MS;
}

static void assign_review(struct patient *p, int doctor)
{
    int room = doctor_location(doctor);
    struct patient *occupant = patient_by_id(clinic_occupant(room));
    struct doctor_work job = {
        .duty = REVIEW_ASSIGNED, .patient = p->id, .bed = p->location, .lease = ++next_lease,
        .simulated = p->follow_up.simulated, .home = doctor <= ROOMS ? room : SUPPORT,
        .due = care_time(p->follow_up.simulated) + (p->follow_up.simulated ? 1000 : ack_timeout * INT64_C(1000))
    };
    if (occupant && occupant->status == CALLED) {
        *occupancy(room) = 0;
        occupant->status = WAITING;
        occupant->destination = -1;
        if (occupant->location == room) occupant->location = WAIT_A;
        assign_seat(occupant);
        enter_waiting(occupant, GENERAL_WAIT);
        move_patient(occupant, room, true, WAIT_A, false);
        care_record(occupant, "call_deferred", doctor);
        record_event("care", "D%02d 延後 %c%02d 的叫號", doctor, case_prefix(occupant), occupant->number);
        ++care_stats.interruptions;
    } else if (occupant && occupant->status == CONSULTING) {
        job.suspended_patient = occupant->id;
        job.remaining = occupant->due > sim.clock ? occupant->due - sim.clock : 0;
        occupant->visit_finished = care_elapsed(occupant);
        care_record(occupant, "consultation_suspended", doctor);
        record_event("care", "D%02d 暫停 %c%02d 的診療", doctor, case_prefix(occupant), occupant->number);
        ++care_stats.interruptions;
    }
    doctor_jobs[doctor] = job;
    p->follow_up.doctor = doctor;
    care_record(p, doctor == p->primary_doctor ? "follow_up_assigned" : "follow_up_delegated", doctor);
    record_event("care", "D%02d 複診指派｜%c%02d %s", doctor, case_prefix(p), p->number, locations[p->location]);
}

static void dispatch_doctors(void)
{
    bool progress;
    do {
        progress = false;
        for (int doctor = 1; doctor <= CLINIC_ROOMS; ++doctor) {
            if (!doctor_can_review(doctor)) continue;
            struct patient *next = NULL;
            for (int i = 0; i < BEDS; ++i) {
                struct patient *p = patient_by_id(beds[i]);
                if (!p || !observing(p) || !p->follow_up.requested_at || p->follow_up.doctor ||
                    active_aid(p->id) || active_transfer(p->id)) continue;
                if (!review_assignment_allowed(p, doctor)) continue;
                bool own = p->primary_doctor == doctor;
                bool next_own = next && next->primary_doctor == doctor;
                if (!next || (own && !next_own) ||
                    (own == next_own && p->follow_up.sequence < next->follow_up.sequence)) next = p;
            }
            if (!next) continue;
            assign_review(next, doctor);
            progress = true;
        }
        // When no doctor can take over, the primary may pause an ordinary visit at a safe point.
        for (int i = 0; i < BEDS; ++i) {
            struct patient *p = patient_by_id(beds[i]);
            if (!p || !observing(p) || !p->follow_up.requested_at || p->follow_up.doctor || !p->primary_doctor ||
                p->primary_doctor > ROOMS || (p->follow_up.simulated && !sim.running) || active_aid(p->id)) continue;
            int doctor = p->primary_doctor;
            if (doctor_jobs[doctor].duty != DOCTOR_IDLE || !review_assignment_allowed(p, doctor) ||
                care_time(p->follow_up.simulated) - p->follow_up.dispatch_at < REVIEW_DELEGATION_MS) continue;
            const struct patient *occupant = patient_by_id(rooms[doctor - 1]);
            if (occupant && occupant->status == CONSULTING && care_elapsed(occupant) >= 5000) {
                assign_review(p, doctor);
                progress = true;
            }
        }
    } while (progress);
}

static void doctor_go(int doctor)
{
    struct doctor_work *job = &doctor_jobs[doctor];
    int64_t at = care_time(job->simulated);
    job->duty = REVIEW_MOVING;
    job->due = at + walk_ms;
    doctor_movement[doctor] = (struct movement){
        .from = job->home, .to = job->bed, .at = at, .simulated = job->simulated, .active = true
    };
}

static void doctor_return(int doctor)
{
    struct doctor_work *job = &doctor_jobs[doctor];
    int64_t at = care_time(job->simulated);
    job->duty = REVIEW_RETURNING;
    job->due = at + walk_ms;
    doctor_movement[doctor] = (struct movement){
        .from = job->bed, .to = job->home, .at = at, .simulated = job->simulated, .active = true
    };
}

static void doctor_resume(int doctor)
{
    struct doctor_work *job = &doctor_jobs[doctor];
    struct patient *p = patient_by_id(job->suspended_patient);
    if (p && p->status == CONSULTING && rooms[doctor - 1] == p->id) {
        p->care_at = care_time(p->care_simulated) - p->visit_finished;
        p->visit_finished = -1;
        p->due = sim.clock + job->remaining;
        care_record(p, "consultation_resumed", doctor);
        record_event("care", "D%02d 恢復 %c%02d 的診療", doctor, case_prefix(p), p->number);
        ++care_stats.resumes;
    }
    memset(job, 0, sizeof(*job));
    memset(&doctor_movement[doctor], 0, sizeof(doctor_movement[doctor]));
}

static void doctor_use_wall_clock(int doctor)
{
    struct doctor_work *job = &doctor_jobs[doctor];
    if (!job->simulated) return;
    int64_t offset = now - sim.clock;
    job->simulated = false;
    job->due += offset;
    if (job->duty == REVIEW_ACTIVE) job->assessment_at += offset;
    if (doctor_movement[doctor].active) {
        doctor_movement[doctor].at += offset;
        doctor_movement[doctor].simulated = false;
    }
}

static void prioritize_procedures(void)
{
    for (enum waiting_kind kind = ER_WAIT; kind <= OR_WAIT; ++kind) {
        bool pending = false, manual_pending = false;
        for (int i = 0; i < PATIENTS; ++i) {
            struct patient *p = &patients[i];
            if (p->id && p->status == queue_status[kind] && !active_aid(p->id) && !active_transfer(p->id)) {
                pending = true;
                if (!p->auto_managed || (kind == ER_WAIT && p->manual_rescue)) {
                    manual_pending = true;
                    break;
                }
            }
        }
        if (!pending) continue;
        int away = 0, paused_return = 0;
        bool available = false, returning = false;
        for (int doctor = ROOMS + 1; doctor <= CLINIC_ROOMS; ++doctor) {
            int room = doctor_location(doctor);
            if (!resource_enabled(room) || waiting_kind_for_room(room) != kind || clinic_occupant(room)) continue;
            struct doctor_work *job = &doctor_jobs[doctor];
            if (job->duty == DOCTOR_IDLE) available = true;
            else if (job->duty == REVIEW_RETURNING || job->cancel_at_arrival) {
                if (job->simulated && !sim.running) paused_return = doctor;
                else returning = true;
            } else if (!job->simulated || sim.running || manual_pending || job->duty == REVIEW_ASSIGNED) {
                away = doctor;
            }
        }
        if (available || returning) continue;
        if (manual_pending && paused_return) {
            doctor_use_wall_clock(paused_return);
            continue;
        }
        if (!away) continue;
        struct doctor_work *job = &doctor_jobs[away];
        struct patient *p = patient_by_id(job->patient);
        if (p && p->follow_up.doctor == away) {
            p->follow_up.doctor = 0;
            care_record(p, "follow_up_deferred", away);
        }
        ++care_stats.interruptions;
        if (manual_pending && !sim.running) doctor_use_wall_clock(away);
        if (job->duty == REVIEW_ASSIGNED) doctor_resume(away);
        else if (job->duty == REVIEW_MOVING) job->cancel_at_arrival = true;
        else doctor_return(away);
    }
}

static void cancel_follow_up(struct patient *p)
{
    if (!p->follow_up.requested_at) return;
    int doctor = p->follow_up.doctor;
    p->follow_up = (struct follow_up){0};
    care_record(p, "follow_up_cancelled", doctor);
    if (!doctor) return;
    struct doctor_work *job = &doctor_jobs[doctor];
    if (p->manual_rescue && !sim.running) doctor_use_wall_clock(doctor);
    if (job->duty == REVIEW_ASSIGNED) doctor_resume(doctor);
    else if (job->duty == REVIEW_MOVING) job->cancel_at_arrival = true;
    else if (job->duty == REVIEW_ARRIVED || job->duty == REVIEW_ACTIVE) doctor_return(doctor);
}

static void doctor_arrive(int doctor, struct patient *p)
{
    struct doctor_work *job = &doctor_jobs[doctor];
    job->duty = REVIEW_ARRIVED;
    job->due = care_time(job->simulated) + 500;
    care_record(p, "follow_up_arrived", doctor);
    ++care_stats.review_arrivals;
    care_stats.review_response += now - p->follow_up.requested_at;
}

static void doctor_start_review(int doctor, struct patient *p)
{
    struct doctor_work *job = &doctor_jobs[doctor];
    job->duty = REVIEW_ACTIVE;
    job->assessment_at = care_time(job->simulated);
    job->due = job->assessment_at + 5000;
    care_record(p, "follow_up_started", doctor);
}

static void finish_review(int doctor, struct patient *p, const char *outcome)
{
    p->follow_up = (struct follow_up){0};
    ++care_stats.reviews;
    care_record(p, "follow_up_finished", doctor);
    doctor_return(doctor);
    if (!strcmp(outcome, "rescue")) {
        triage(p, 1, true, true, doctor_jobs[doctor].simulated);
        struct task *support = new_task(CLINICAL_SUPPORT, p->location, p->id, STAFF);
        if (support) {
            support->handoff = true;
            support->auto_managed = p->auto_managed;
            p->waiting_support_requested = true;
        }
        return;
    }
    p->condition = STABLE;
    if (!strcmp(outcome, "adjust")) {
        int64_t current = care_time(p->observation.simulated);
        if (p->observation.due < current) p->observation.due = current;
        p->observation.due += care_settings.round_interval * INT64_C(1000);
        care_record(p, "observation_extended", doctor);
    }
    if (!strcmp(outcome, "discharge")) release_bed(p, "主責醫師複診");
}

static void follow_up_tick(void)
{
    for (int doctor = 1; doctor <= CLINIC_ROOMS; ++doctor) {
        struct doctor_work *job = &doctor_jobs[doctor];
        if (job->duty == DOCTOR_IDLE || (job->simulated && !sim.running) || care_time(job->simulated) < job->due) continue;
        if (job->duty == REVIEW_RETURNING) {
            doctor_resume(doctor);
            continue;
        }
        if (job->cancel_at_arrival) {
            doctor_return(doctor);
            continue;
        }
        struct patient *p = patient_by_id(job->patient);
        if (!job->simulated) {
            if (job->duty == REVIEW_ASSIGNED) {
                if (p && p->follow_up.doctor == doctor) {
                    p->follow_up.doctor = 0;
                    p->follow_up.unresponsive_doctor = doctor;
                    p->follow_up.retry_at = now + ack_timeout * INT64_C(1000);
                    care_record(p, "follow_up_ack_timeout", doctor);
                    record_event("timeout", "D%02d 未接複診｜%c%02d 重新派工", doctor, case_prefix(p), p->number);
                }
                doctor_resume(doctor);
            }
            continue;
        }
        if (!p || !observing(p)) continue;
        if (job->duty == REVIEW_ASSIGNED) doctor_go(doctor);
        else if (job->duty == REVIEW_MOVING) doctor_arrive(doctor, p);
        else if (job->duty == REVIEW_ARRIVED && !active_aid(p->id)) doctor_start_review(doctor, p);
        else if (job->duty == REVIEW_ACTIVE && !active_aid(p->id)) finish_review(doctor, p, "continue");
    }
}

static void staff_takes_patient(struct patient *p)
{
    if (p->care_simulated && p->visit_finished < 0) {
        p->care_at += now - sim.clock;
        p->care_simulated = false;
    }
    p->auto_managed = false;
    p->staff_managed = true;
    movement_use_wall_clock(&p->movement);
    for (int i = 0; i < PROCEDURES; ++i)
        if (procedures[i] == p->id) movement_use_wall_clock(&support_movement[i]);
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
    if ((task->progress == EN_ROUTE || task->progress == RESUMING) && task->route_simulated) {
        task->route_at += now - sim.clock;
        task->fetch_at += now - sim.clock;
        if (task->progress == RESUMING) task->safe_at += now - sim.clock;
        task->route_simulated = false;
    }
    if (task->progress == PARKING_CART && task->parking_simulated) {
        task->safe_at += now - sim.clock;
        task->parking_simulated = false;
    }
    if ((task->progress == PICKED_UP || task->progress == ARRIVED) && task->arrival_simulated) {
        task->arrival_at += now - sim.clock;
        task->arrival_simulated = false;
        if (task->kind == TRANSPORT) {
            struct patient *p = patient_by_id(task->patient);
            if (p && p->transfer_simulated) {
                p->transfer_clock_at += now - sim.clock;
                p->transfer_simulated = false;
            }
        }
    }
    if (task->progress == RETURNING && task->return_simulated) {
        task->return_at += now - sim.clock;
        task->return_simulated = false;
    }
    if (task->kind == TRIAGE_WORK) {
        struct patient *p = patient_by_id(task->patient);
        if (p) staff_takes_patient(p);
    } else if (task->kind == TRANSPORT && specialist_location(task->bed)) {
        movement_use_wall_clock(&support_movement[procedure_slot(task->bed)]);
    }
    record_event("simulation", "N%02d 以手機接管任務 #%d", task->nurse, task->id);
}

static struct task *start_triage(struct patient *p, int nurse, bool automated, int station)
{
    if (p->ambulance && !p->ambulance_triaged) return NULL;
    if (station < TR_1 || station >= TR_1 + enabled_triage || triage_at(station) || triage_patient(station))
        return NULL;
    struct task *task = new_task(TRIAGE_WORK, station, p->id, p->simulated ? SIMULATOR : STAFF);
    if (!task) return NULL;
    assign(task, nurse);
    task->auto_managed = automated;
    p->status = TRIAGING;
    if (!automated) staff_takes_patient(p);
    p->triage_arrived_at = p->triage_started_at = 0;
    if (!controlled(task)) accept_task(task, automated);
    return task;
}

static void advance_triage(void)
{
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (!task->id || task->kind != TRIAGE_WORK || task->progress != EN_ROUTE) continue;
        struct patient *p = patient_by_id(task->patient);
        if (!p || p->status != TRIAGING) continue;
        if (!p->triage_arrived_at && care_time(p->movement.simulated) - p->movement.at >= walk_ms) {
            p->location = task->location;
            p->destination = -1;
            p->triage_arrived_at = now;
            ++revision;
        }
        if (!p->triage_arrived_at || travel_elapsed(task) < task->approach_ms) continue;
        arrive_task(task, task->route_simulated);
        p->triage_started_at = now;
        task->due = sim.clock + 1600;
        record("N%02d 開始檢傷 %c%02d", task->nurse, case_prefix(p), p->number);
    }
}

static void finish_triage(struct task *task, struct patient *p, int level, bool bed, bool er, bool automated)
{
    p->status = TRIAGE;
    if (!automated) staff_takes_patient(p);
    else if (p->simulated) p->needs_stretcher = !p->ambulance && p->number % 8 == 7 && level > 1;
    if (p->needs_stretcher) {
        p->movement = (struct movement){0};
        p->previous_count = 0;
    }
    triage(p, level, bed, er, automated);
    if (p->needs_er) {
        task->handoff = true;
        care_record(p, "rescue_support", -task->nurse);
    } else complete_task(task, automated);
}

static void start_ambulance_triage(struct task *task, struct patient *p, bool automated)
{
    int trolley = task->trolley;
    corridor_carts[trolley - 1].bay = 0;
    corridor_carts[trolley - 1].original_task = 0;
    p->trolley = trolley;
    p->status = TRIAGING;
    p->triage_started_at = p->triage_arrived_at = now;
    arrive_task(task, automated);
    task->due = sim.clock + 1600;
    if (p->level == 1 && !collect_waiting(ER_WAIT).count) {
        for (int i = 0; i < enabled_er; ++i) {
            if (procedures[i] || doctor_jobs[ROOMS + i + 1].duty != DOCTOR_IDLE) continue;
            call_specialist(ER_1 + i, automated);
            record_event("support", "D%02d 依救護車危急預告前往 ER%02d 待命",
                         ROOMS + i + 1, i + 1);
            break;
        }
    }
    record_event("ambulance", "N%02d 使用 T%02d 接到 S%02d｜入口檢傷 #%d",
                 task->nurse, trolley, p->number, task->id);
}

static void finish_ambulance_triage(struct task *task, struct patient *p, int level, bool bed, bool er, bool automated)
{
    int reception_id = task->id;
    p->ambulance_triaged = true;
    p->reception_nurse = task->nurse;
    p->status = TRIAGE;
    trolleys[task->trolley - 1] = -p->id;
    complete_task(task, automated);
    triage(p, level, bed, er, automated);
    record_event("ambulance", "S%02d 入口檢傷完成｜Level %d｜任務 #%d", p->number, level, reception_id);
}

static void pickup_patient(struct task *task, struct patient *p, bool automated)
{
    if (task->reception) {
        start_ambulance_triage(task, p, automated);
        return;
    }
    struct task *handoff = handoff_task(p->id);
    if (handoff) {
        care_record(p, "rescue_handoff", -task->nurse);
        record_event("care", "N%02d 與 N%02d 完成 %c%02d 急救交接",
                     handoff->nurse, task->nurse, case_prefix(p), p->number);
        complete_task(handoff, automated);
    }
    corridor_carts[task->trolley - 1].bay = 0;
    corridor_carts[task->trolley - 1].original_task = 0;
    end_observation(p);
    p->transfer_started_at = now;
    p->transfer_delivered_at = 0;
    p->transfer_clock_at = automated ? sim.clock : now;
    p->transfer_simulated = automated;
    p->transfer_duration = 0;
    task->progress = PICKED_UP;
    task->arrived = now;
    task->arrival_at = automated ? sim.clock : now;
    task->arrival_simulated = automated;
    task->route_elapsed = (task->route_simulated ? sim.clock : now) - task->route_at;
    task->due = sim.clock + walk_ms + 1000;
    if (er_bed(task->bed)) {
        p->status = MOVING_ER;
        rescue_step(p, ER_TRANSFER);
        ++stats[p->simulated].transfer_count;
        stats[p->simulated].transfer_wait += now - task->created;
    } else if (task->bed == OR_1) {
        p->status = MOVING_OR;
        rescue_step(p, OR_TRANSFER);
    } else if (bay_location(task->bed)) p->status = MOVING_BAY;
    else if (task->bed < BED_1) p->status = MOVING_ROOM;
    else p->status = MOVING_BED;
    p->movement = (struct movement){0};
    p->previous_count = 0;
    release_room(p);
    record_event("protection", "N%02d 以 T%02d 接到 %c%02d｜前往 %s", task->nurse, task->trolley,
           case_prefix(p), p->number, locations[task->bed]);
}

static void deliver_patient(struct task *task, struct patient *p, bool automated)
{
    p->transfer_duration = transfer_elapsed(p);
    p->transfer_delivered_at = now;
    task->progress = RETURNING;
    task->return_simulated = automated;
    task->return_at = automated ? sim.clock : now;
    bool parked = bay_location(task->bed) ||
        (task->bed >= ROOM_1 && task->bed <= ROOM_3 && p->needs_stretcher);
    if (bay_location(task->bed)) {
        p->status = p->needs_er ? WAIT_ER : WAITING;
        p->waiting_support_requested = false;
        p->waiting_round_due = care_time(p->auto_managed) + care_settings.round_interval * INT64_C(1000);
    } else if (er_bed(task->bed)) p->status = ER_ARRIVED;
    else if (task->bed == OR_1) p->status = OR_ARRIVED;
    else if (task->bed < BED_1) p->status = CALLED;
    else {
        p->status = p->postop_pending ? RECOVERY : IN_BED;
        rescue_step(p, POST_OP);
    }
    p->location = task->bed;
    p->stopped_path.length = 0;
    if (parked) {
        p->trolley = task->trolley;
        trolleys[p->trolley - 1] = -p->id;
        task->progress = DONE;
        task->finished = now;
        nurse_returns_to_station(task->nurse, p->location, 0, automated);
    } else p->trolley = 0;
    care_record(p, "transport_delivered", -task->nurse);
    if (observing(p)) start_observation(p);
    p->destination = p->status == CALLED ? task->bed : -1;
    if (specialist_location(p->location)) {
        record_event("handoff", "%c%02d 已交接至 %s", case_prefix(p), p->number, locations[p->location]);
    }
    p->due = sim.clock + ((p->status == IN_BED || p->status == RECOVERY)
        ? (sim.bed_pressure_until > sim.clock ? 90000 : 22000) + walk_ms : 250);
    struct task *pending = active_aid(p->id);
    if (pending && pending->progress == QUEUED) {
        pending->location = p->location;
        record_event("handoff", "%c%02d 已達安全交接點｜立即派工評估 #%d",
                     case_prefix(p), p->number, pending->id);
    }
    struct task *nursing = active_patient_task(p->id, NURSING_HELP);
    if (nursing && nursing->progress == QUEUED) nursing->location = p->location;
    record("N%02d 確認 %c%02d %s %s｜%s T%02d", task->nurse, case_prefix(p), p->number,
           observing(p) ? "入住" : "抵達", locations[p->location],
           parked ? "病患保留" : "護理師歸還", task->trolley);
}

static void finish_returns(void)
{
    // An ER physician may stage in parallel with ambulance triage, without holding a bed.
    bool waiting_reception = false;
    for (int i = 0; i < PATIENTS; ++i) {
        const struct patient *p = &patients[i];
        if (p->id && p->ambulance && !p->ambulance_triaged && p->status == TRIAGING && p->level == 1) {
            waiting_reception = true;
            break;
        }
    }
    if (!waiting_reception) {
        for (int i = 0; i < PROCEDURES; ++i) {
            struct movement *motion = &support_movement[i];
            if (procedures[i] || !motion->active || motion->to != ER_1 + i ||
                !specialist_has_arrived(ER_1 + i)) continue;
            bool automated = motion->simulated;
            *motion = (struct movement){.from = ER_1 + i, .to = SUPPORT, .active = true,
                                        .simulated = automated, .at = care_time(automated)};
            ++revision;
        }
    }
    bool released = false;
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (!task->id) continue;
        if (task->trolley && task->cart_origin && task->progress == EN_ROUTE &&
            travel_elapsed(task) >= task->approach_ms && corridor_carts[task->trolley - 1].bay == task->cart_origin) {
            corridor_carts[task->trolley - 1].bay = 0;
            corridor_carts[task->trolley - 1].original_task = 0;
            ++revision;
        }
        if (task->return_only && task->progress == EN_ROUTE && travel_elapsed(task) >= task->approach_ms) {
            task->progress = RETURNING;
            task->return_simulated = task->route_simulated;
            task->return_at = care_time(task->return_simulated);
            ++revision;
        }
        if (task->progress == RESUMING) {
            if (task->kind == TRIAGE_WORK) {
                if (travel_elapsed(task) < walk_ms) continue;
                task->progress = ARRIVED;
                task->arrived = now;
                task->arrival_at = task->route_simulated ? sim.clock : now;
                task->arrival_simulated = task->route_simulated;
                task->due = sim.clock + task->remaining_ms;
            } else {
                if (travel_elapsed(task) < 250) continue;
                task->progress = EN_ROUTE;
            }
            ++revision;
            continue;
        }
        if (task->progress == PARKING_CART) {
            int64_t clock = task->parking_simulated ? sim.clock : now;
            if (clock - task->safe_at < task->parking_ms) continue;
            suspend_task(task, true);
            released = true;
            continue;
        }
        if (task->progress != RETURNING) continue;
        int64_t clock = task->return_simulated ? sim.clock : now;
        if (clock - task->return_at < walk_ms) continue;
        free_trolley(task);
        nurse_returns_to_station(task->nurse, PARKING, task->trolley, task->return_simulated);
        task->progress = DONE;
        task->finished = now;
        released = true;
        record_event("release", "N%02d 已歸還 T%02d｜可派工", task->nurse, task->trolley);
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

static struct patient *add_arrival(bool ambulance, int level, bool needs_bed, int delay, int scenario)
{
    int simulated = 0;
    for (int i = 0; i < PATIENTS; ++i)
        if (patients[i].simulated) ++simulated;
    if (simulated >= PATIENTS - RESERVED_PHONE_SLOTS) return NULL;
    struct patient *p = new_patient("@simulation", "自動模擬病患", ambulance ? AMBULANCE_BAY : WAIT_A);
    if (!p) return NULL;
    --next_number;
    p->number = ++sim.spawned;
    p->simulated = true;
    p->auto_managed = true;
    p->ambulance = ambulance;
    p->demo_scenario = scenario;
    p->needs_stretcher = ambulance;
    uint32_t severity = level ? 0 : random_next() % 40;
    p->level = level ? level : severity < (ambulance ? 28u : 1u) ? 1 : 2 + (int)(severity % 4);
    p->needs_er = p->level == 1;
    p->previous_care = TRIAGE;
    p->needs_bed = level ? needs_bed : ambulance || sim.bed_pressure_until > sim.clock || random_next() % 4 == 0;
    p->due = sim.clock + walk_ms + (level ? delay : (int)(random_next() % 5) * 500);
    if (ambulance) {
        p->ambulance_at = sim.clock;
        record_event("ambulance", "救護車抵達｜S%02d 等候推床接駁", p->number);
        buzzer_submit(BUZZER_AMBULANCE, p->id, audio_group(p));
    } else move_patient(p, ENTRY, false, WAIT_A, false);
    record("S%02d 掛號｜%s", p->number, ambulance ? "救護車入口" : "急診入口");
    return p;
}

static struct patient *spawn_profile(bool ambulance, int level, bool needs_bed, int delay)
{
    return add_arrival(ambulance, level, needs_bed, delay, 0);
}

static struct patient *arrive_ambulance(void)
{
    return add_arrival(true, 1, true, 0, presentation.stage == 5 ? 5 : 0);
}

static struct patient *spawn_patient(bool ambulance)
{
    return spawn_profile(ambulance, 0, false, 0);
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
    if (last_queue_tick && (!sim.configured || sim.running))
        queue_clock += (now - last_queue_tick) * (sim.running ? sim.speed : 1);
    last_queue_tick = now;
    if (!sim.running) return;
    sim.clock += (now - sim.last_tick) * sim.speed;
    sim.last_tick = now;
}

// Both NPCs and authenticated confirmations use the same clinical outcomes.
static void advance_work(struct task *t)
{
    struct patient *p = patient_by_id(t->patient);
    if (t->progress == ASSIGNED && (!t->delay_ack || t->reassignments))
        accept_task(t, true);
    else if (t->kind == TRANSPORT) {
        if (t->progress == EN_ROUTE && p && ready_for_pickup(t, p))
            pickup_patient(t, p, true);
        else if (t->progress == PICKED_UP && p) deliver_patient(t, p, true);
        else if (t->reception && t->progress == ARRIVED && p)
            finish_ambulance_triage(t, p, p->level, p->needs_bed, p->needs_er, true);
    } else if (t->kind == TRIAGE_WORK && t->progress == ARRIVED && p) {
        finish_triage(t, p, p->level, p->needs_bed, p->needs_er, true);
    } else if (t->progress == EN_ROUTE) arrive_task(t, true);
    else if (t->progress == ARRIVED && (t->kind != CLINICAL_SUPPORT || t->waiting_support)) {
        if (p && observing(p) && (urgent(t->kind) || t->kind == ROUND || t->kind == NURSING_HELP)) {
            enum condition condition = p->force_er_on_help ? CRITICAL :
                t->demo_assessment != STABLE ? t->demo_assessment : assess_observation(p);
            p->force_er_on_help = false;
            finish_observation_check(t, p, condition, true);
            return;
        }
        if (p && t->kind == WAITING_ROUND) {
            finish_waiting_round(t, p, assess_observation(p) == CRITICAL, true);
            return;
        }
        if (p && urgent(t->kind) && p->status != DISCHARGED) {
            unsigned severity = random_next() % 40;
            if (p->needs_er || p->force_er_on_help || t->demo_assessment == CRITICAL || severity == 0) {
                p->force_er_on_help = false;
                triage(p, 1, p->needs_bed, true, true);
            }
            else if (p->level > 2 && severity < 7) triage(p, 2, p->needs_bed, false, true);
        }
        complete_task(t, true);
    }
}

static void simulation_tick(void)
{
    if (!sim.running) return;
    if (sim.phase == 1 && sim.clock >= sim.scenario_at + sim.low_seconds * INT64_C(1000)) {
        sim.phase = 2;
        sim.scenario_at += sim.low_seconds * INT64_C(1000);
        record_event("scenario", "H・突發到院開始");
    }
    if (sim.phase == 2) {
        int64_t elapsed = sim.clock - sim.scenario_at, span = sim.burst_seconds * INT64_C(1000);
        if (sim.drain && !sim.burst_scenario) sim.burst_attempted = sim.burst_count;
        while (sim.burst_attempted < sim.burst_count &&
               sim.burst_attempted * span / sim.burst_count <= elapsed) {
            ++sim.burst_attempted;
            if (add_arrival(false, 0, false, 0, sim.burst_scenario)) ++sim.burst_spawned;
        }
        if (elapsed >= span) {
            sim.phase = 3;
            sim.next_arrival = sim.clock + sim.interval * INT64_C(1000);
            record_event("scenario", "%s突發結束，進入恢復階段", sim.burst_scenario ? "" : "H・");
        }
    }
    if ((!experiment_clock || presentation.stage) && !sim.drain && sim.phase != 2 && sim.clock >= sim.next_arrival) {
        sim.next_arrival = sim.clock + sim.interval * INT64_C(1000);
        if (spawn_patient((sim.spawned + 1) % 6 == 0) && !sim.phase && sim.spawned % 9 == 0) {
            record_event("surge", "多位模擬病患同時求助");
            stress_tasks(AID, 6, false);
        }
    }
    for (int i = 0; i < TASKS; ++i) {
        struct task *t = &tasks[i];
        if (!t->id || !t->auto_managed || (t->handoff && t->progress == ARRIVED) || t->due > sim.clock) continue;
        if (!controlled(t)) advance_work(t);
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
            if (!tasked) {
                discharged_archive[archived_count++ % CARE_ARCHIVE] = *p;
                *p = (struct patient){0};
            }
        } else if (p->auto_managed && p->status == TRIAGE && !p->ambulance) {
            if (!next_triage || p->id < next_triage->id) next_triage = p;
        } else if (p->auto_managed && p->status == CALLED) {
            start_visit(p, p->destination - ROOM_1 + 1);
        } else if (p->auto_managed && p->status == CONSULTING) {
            finish_visit(p, p->location - ROOM_1 + 1, p->needs_bed);
        } else if (p->auto_managed && (p->status == ER_ARRIVED || p->status == OR_ARRIVED)) {
            start_procedure(p);
        } else if (p->auto_managed && p->status == RESUSCITATING) {
            // Deterministic simulated clinical assessment, independent of triage and source.
            unsigned assessment = (unsigned)care_choice(p, 0, 100);
            bool surgery = p->demo_surgery || assessment < (unsigned)care_settings.surgery_rate;
            int urgency = p->demo_surgery ? 1 : (int)(assessment % 3) + 1;
            finish_procedure(p, surgery ? "surgery" : p->needs_bed ? "bed" : "resume", urgency);
        } else if (p->auto_managed && p->status == OPERATING) {
            finish_procedure(p, "bed", 0);
        }
    }
    settle();
    int station = free_triage();
    if (next_triage && station >= 0) {
        if (manual_available() && sim.clock - next_triage->due < 5000 && next_triage->level > 2) return;
        const struct task request = {.kind = TRIAGE_WORK, .patient = next_triage->id, .location = station};
        int nurse = free_nurse(0, &request);
        if (nurse) start_triage(next_triage, nurse, true, station);
    }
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
    if ((task->progress == PARKING_CART && task->parking_simulated) ||
        (task->progress == RESUMING && task->route_simulated)) task->safe_at -= sim.clock;
}

static bool in_reset_scope(const struct patient *p, int scenario)
{
    return p && p->simulated && (!scenario || p->demo_scenario == scenario);
}

static bool presentation_reset_safe(int scenario)
{
    for (int i = 0; i < PATIENTS; ++i) {
        const struct patient *p = &patients[i];
        if (p->id && in_reset_scope(p, scenario) &&
            (in_transport(p) || p->status == RESUSCITATING || p->status == OPERATING)) return false;
    }
    for (int i = 0; i < TASKS; ++i) {
        const struct task *t = &tasks[i];
        if (t->progress == ARRIVED && in_reset_scope(patient_by_id(t->patient), scenario) &&
            (t->reception || t->handoff || t->kind == CLINICAL_SUPPORT)) return false;
    }
    for (int doctor = 1; doctor <= CLINIC_ROOMS; ++doctor)
        if (doctor_jobs[doctor].duty == REVIEW_ACTIVE &&
            in_reset_scope(patient_by_id(doctor_jobs[doctor].patient), scenario)) return false;
    return true;
}

static void remove_simulated_task(struct task *t, bool rebase)
{
    if (t->kind == TRANSPORT && t->progress == RETURNING) {
        t->return_only = true;
        t->patient = t->patient_number = t->rescue_id = 0;
        t->simulated_patient = false;
        if (rebase) rebase_task_clock(t);
        return;
    }
    if (t->kind == TRANSPORT && t->progress != DONE && t->trolley) {
        int bay = corridor_carts[t->trolley - 1].bay;
        if (t->progress == PARKING_CART || pushing_empty_cart(t) ||
            (bay && t->progress == EN_ROUTE)) {
            if (t->progress != PARKING_CART) {
                remember_interruption(t, NULL);
                park_for_interruption(t);
            }
            t->cancel_after_park = true;
            t->auto_managed = false;
            if (t->parking_simulated) {
                t->parking_simulated = false;
                t->safe_at += now - sim.clock;
            }
            return;
        }
        if (bay) {
            recover_parked_cart(t, bay);
            t->auto_managed = false;
            return;
        }
        free_trolley(t);
    }
    if (t->progress == EN_ROUTE && t->nurse) {
        remember_interruption(t, NULL);
        nurse_checkpoint[t->nurse] = t->checkpoint;
        nurse_access[t->nurse] = diverted_access(t);
    } else if (t->progress == ARRIVED && t->nurse) {
        nurse_returns_to_station(t->nurse, t->location, 0, false);
    }
    *t = (struct task){0};
}

static void clear_simulated_cases(int scenario, bool rebase)
{
    for (int doctor = 1; doctor <= CLINIC_ROOMS; ++doctor) {
        struct doctor_work *job = &doctor_jobs[doctor];
        if (in_reset_scope(patient_by_id(job->suspended_patient), scenario)) job->suspended_patient = 0;
        if (in_reset_scope(patient_by_id(job->patient), scenario)) doctor_resume(doctor);
        else if (rebase && job->simulated) {
            job->due -= sim.clock;
            job->assessment_at -= sim.clock;
            doctor_movement[doctor].at -= sim.clock;
        }
    }
    for (int i = 0; i < TASKS; ++i) {
        struct task *t = &tasks[i];
        if (!t->id) continue;
        struct patient *p = patient_by_id(t->patient);
        if (in_reset_scope(p, scenario) || (!scenario && t->simulated_patient)) {
            if (t->source == GPIO && t->kind == ON_SITE && t->progress != DONE) {
                // The physical request still exists after its simulated case is cleared.
                t->patient = t->patient_number = 0;
                t->simulated_patient = false;
                struct rescue_report *report = find_report(t->rescue_id);
                if (report) {
                    report->patient = report->number = report->level = 0;
                    report->simulated = false;
                }
                if (p) p->rescue_id = 0;
            } else {
                remove_simulated_task(t, rebase);
                continue;
            }
        }
        if (rebase) {
            if (t->source == REAPER) t->source = CONTROLLER;
            rebase_task_clock(t);
        }
    }
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        if (in_reset_scope(p, scenario)) {
            if (p->trolley && trolleys[p->trolley - 1] == -p->id) trolleys[p->trolley - 1] = 0;
            if (scenario && report_for(p)) rescue_step(p, RESOLVED);
            *p = (struct patient){0};
        } else if (rebase && p->id) {
            if (p->auto_managed && p->waiting_round_due) p->waiting_round_due -= sim.clock;
            if (p->auto_managed) p->due -= sim.clock;
            if (p->observation.simulated) {
                p->observation.since -= sim.clock;
                p->observation.due -= sim.clock;
                p->observation.next_round -= sim.clock;
            }
            if (p->follow_up.simulated) p->follow_up.dispatch_at -= sim.clock;
            if (p->care_simulated && p->visit_finished < 0) p->care_at -= sim.clock;
            if (p->transfer_simulated && !p->transfer_delivered_at) p->transfer_clock_at -= sim.clock;
            if (p->movement.simulated) p->movement.at -= sim.clock;
            if (p->ambulance) p->ambulance_at -= sim.clock;
            for (int j = 0; j < p->previous_count; ++j)
                if (p->previous[j].movement.simulated) p->previous[j].movement.at -= sim.clock;
        }
    }
    for (int i = 0; i < ROOMS; ++i)
        if (!patient_by_id(rooms[i])) rooms[i] = 0;
    for (int i = 0; i < BEDS; ++i)
        if (!patient_by_id(beds[i])) beds[i] = 0;
    for (int i = 0; i < WAITING_BAYS; ++i)
        if (!patient_by_id(waiting_bays[i])) waiting_bays[i] = 0;
    for (int i = 0; i < PROCEDURES; ++i) {
        struct movement *motion = &support_movement[i];
        if (!patient_by_id(procedures[i])) procedures[i] = 0;
        if (rebase && motion->simulated) motion->at -= sim.clock;
    }
    buzzer_cancel(scenario ? 1u << BUZZER_SCENARIO(scenario) : BUZZER_SIMULATION_MASK);
}

static void reset_simulation(int seed, int initial, int interval, int speed)
{
    clear_simulated_cases(0, true);
    for (int i = 1; i <= NURSES; ++i)
        if (nurse_return[i].motion.simulated) nurse_return[i].motion.at -= sim.clock;
    memset(&sim, 0, sizeof(sim));
    congestion = (struct congestion){.level = congestion.level, .pending = congestion.level};
    congestion_last = 0;
    memset(congestion_duration, 0, sizeof(congestion_duration));
    reset_controller();
    stats[1] = (struct statistics){0};
    for (int i = 0; i < RESCUE_REPORTS; ++i)
        if (reports[i].simulated) reports[i] = (struct rescue_report){0};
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
        if (!p) break;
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
           "\"interval\":%d,\"speed\":%d,\"clock_ms\":%" PRId64 ",\"spawned\":%d,\"aging_interval\":%d,"
           "\"auto_arrivals\":%s,\"phase\":%d,\"burst_spawned\":%d}",
           sim.configured ? "true" : "false", sim.running ? "true" : "false",
           sim.configured ? sim.seed : 42, sim.configured ? sim.initial : 15,
           sim.configured ? sim.interval : 8, sim.configured ? sim.speed : 1, sim.clock, sim.spawned,
           aging_interval, sim.drain ? "false" : "true", sim.phase, sim.burst_spawned);
}

static const char *clinic_stage(const struct patient *p, int room)
{
    if (!resource_enabled(room)) return "disabled";
    if (doctor_jobs[clinic_index(room) + 1].duty != DOCTOR_IDLE) return "call_paused";
    if (!p) return specialist_location(room) ? "standby" : "available";
    if (p->status == CALLED) {
        int64_t clock = p->movement.simulated ? sim.clock : now;
        return p->movement.active && clock - p->movement.at < walk_ms ? "heading_to_room" : "at_room";
    }
    return statuses[p->status];
}

static const char *clinic_doctor_stage(int room, const char *stage)
{
    if (specialist_location(room)) {
        const struct movement *motion = &support_movement[procedure_slot(room)];
        if (motion->active && (motion->simulated ? sim.clock : now) - motion->at < walk_ms) {
            if (motion->to == SUPPORT) return "returning_to_support";
            if (motion->from == SUPPORT) return "heading_to_er";
        }
    }
    return stage;
}

static void clinic_case_json(struct output *out, const struct patient *p)
{
    if (p) append(out, "\"%c%02d\"", case_prefix(p), p->number);
    else append(out, "null");
}

static int forecast_room(const struct waiting_entry *entry, enum waiting_kind kind, const int *turns)
{
    if (entry->hold) return -1;
    int next = -1;
    for (int i = 0; i < CLINIC_ROOMS; ++i) {
        int room = call_order[i];
        if (resource_enabled(room) && waiting_kind_for_room(room) == kind &&
            doctor_jobs[clinic_index(room) + 1].duty == DOCTOR_IDLE &&
            (next < 0 || turns[clinic_index(room)] < turns[clinic_index(next)])) next = room;
    }
    return next;
}

static void wait_rows_json(struct output *out, enum waiting_kind kind, const struct waiting_queue *queue,
                           const int *projected)
{
    append(out, "[");
    for (int i = 0; i < queue->count; ++i) {
        const struct waiting_entry *entry = &queue->entries[i];
        const struct patient *p = entry->patient;
        append(out, "%s{\"rank\":%d,\"patient_id\":%d,\"patient\":", i ? "," : "", i + 1, p->id);
        clinic_case_json(out, p);
        append(out, ",\"level\":%d,\"wait_seconds\":%" PRId64
               ",\"entered_at_ms\":%" PRId64 ",\"hold\":",
               p->level, entry->elapsed / 1000, p->waits[kind].entered_at);
        if (entry->hold) json_string(out, entry->hold);
        else append(out, "null");
        append(out, ",\"projected_room\":");
        if (projected[i] >= 0) json_string(out, locations[projected[i]]);
        else append(out, "null");
        if (kind == GENERAL_WAIT)
            append(out, ",\"effective_priority\":%d,\"aging_boost\":%d",
                   entry->priority, p->level > entry->priority ? p->level - entry->priority : 0);
        else if (kind == ER_WAIT) {
            const struct task *support = on_site_support(p);
            append(out, ",\"transport_state\":\"%s\"",
                   support ? progresses[support->progress] : er_full() ? "waiting_for_er" : "waiting_for_dispatch");
        } else {
            append(out, ",\"surgery_urgency\":%d,\"resource_state\":\"%s\"", entry->priority,
                   clinic_occupant(OR_1) ? "occupied" : free_nurse(0, NULL) ? "available" : "waiting_for_staff");
        }
        append(out, "}");
    }
    append(out, "]");
}

static void clinic_schedule_json(struct output *out)
{
    struct waiting_queue queues[WAITING_KINDS];
    int projected_rooms[WAITING_KINDS][PATIENTS];
    int turns[CLINIC_ROOMS] = {0};
    int waiting[CLINIC_ROOMS] = {0};
    const struct patient *occupants[CLINIC_ROOMS];
    const struct patient *up_next[CLINIC_ROOMS] = {0};
    for (int i = 0; i < CLINIC_ROOMS; ++i) {
        const struct patient *p = patient_by_id(clinic_occupant(clinic_locations[i]));
        occupants[i] = p;
        // Each occupied room consumes a turn. Rooms awaiting bed transfer consume one extra.
        if (p) turns[i] = (p->status == WAIT_BED || p->status == BED_RESERVED) ? 2 : 1;
    }
    for (int kind = GENERAL_WAIT; kind < WAITING_KINDS; ++kind) {
        queues[kind] = collect_waiting(kind);
        const struct waiting_queue *queue = &queues[kind];
        for (int i = 0; i < queue->count; ++i) {
            int room = forecast_room(&queue->entries[i], kind, turns);
            projected_rooms[kind][i] = room;
            if (room < 0) continue;
            int index = clinic_index(room);
            if (!up_next[index]) up_next[index] = queue->entries[i].patient;
            ++waiting[index];
            ++turns[index];
        }
    }

    append(out, "{\"rooms\":[");
    for (int i = 0; i < CLINIC_ROOMS; ++i) {
        int room = clinic_locations[i];
        const struct patient *p = occupants[i];
        const char *stage = clinic_stage(p, room);
        append(out, "%s{\"location\":\"%s\",\"doctor\":\"D%02d\",\"stage\":\"%s\","
               "\"doctor_stage\":\"%s\",\"patient\":", i ? "," : "", locations[room], i + 1, stage,
               clinic_doctor_stage(room, stage));
        clinic_case_json(out, p);
        append(out, ",\"consultation_seconds\":");
        if (p && p->started >= 0 && (p->status == CONSULTING || p->status == RESUSCITATING ||
                                    p->status == OPERATING || p->visit_finished >= 0))
            append(out, "%" PRId64, care_elapsed(p) / 1000);
        else append(out, "null");
        append(out, ",\"waiting_count\":%d,\"next_patient\":", waiting[i]);
        clinic_case_json(out, up_next[i]);
        append(out, ",\"utilization\":%.4f}", usage.room_total[i] ?
               (double)usage.room_busy[i] / usage.room_total[i] : 0.0);
    }

    append(out, "],\"er_shortage\":%s,\"queues\":{\"general\":",
           queues[ER_WAIT].count && er_full() ? "true" : "false");
    wait_rows_json(out, GENERAL_WAIT, &queues[GENERAL_WAIT], projected_rooms[GENERAL_WAIT]);
    append(out, ",\"er\":");
    wait_rows_json(out, ER_WAIT, &queues[ER_WAIT], projected_rooms[ER_WAIT]);
    append(out, ",\"or\":");
    wait_rows_json(out, OR_WAIT, &queues[OR_WAIT], projected_rooms[OR_WAIT]);
    append(out, "}}");
}

static void timing_json(struct output *out, const struct patient *p)
{
    append(out, "{\"registered_at_ms\":%" PRId64 ",\"general_wait_ms\":%" PRId64
           ",\"total_general_wait_ms\":%" PRId64 ",\"er_wait_ms\":%" PRId64 ",\"or_wait_ms\":%" PRId64,
           p->registered, queue_elapsed(&p->waits[GENERAL_WAIT]), total_general_wait(p),
           queue_elapsed(&p->waits[ER_WAIT]), queue_elapsed(&p->waits[OR_WAIT]));
    const int64_t values[] = {
        p->emergency_requested_at, p->confirmed_critical_at, p->transfer_started_at, p->transfer_delivered_at,
        p->treatment_started_at[GENERAL_WAIT], p->treatment_started_at[ER_WAIT], p->treatment_started_at[OR_WAIT]
    };
    static const char *const keys[] = {
        "emergency_requested_at_ms", "confirmed_critical_at_ms", "transfer_started_at_ms", "transfer_delivered_at_ms",
        "consultation_started_at_ms", "resuscitation_started_at_ms", "surgery_started_at_ms"
    };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
        append(out, ",\"%s\":", keys[i]);
        if (values[i]) append(out, "%" PRId64, values[i]);
        else append(out, "null");
    }
    append(out, ",\"transfer_elapsed_ms\":%" PRId64 "}", transfer_elapsed(p));
}

static void role_json(struct output *out, int actor)
{
    if (actor) append(out, "\"%c%02d\"", actor < 0 ? 'N' : 'D', abs(actor));
    else append(out, "null");
}

static void care_json(struct output *out, const struct patient *p)
{
    append(out, ",\"primary_doctor_id\":");
    role_json(out, p->primary_doctor);
    append(out, ",\"initial_doctor_id\":");
    role_json(out, p->initial_doctor);
    append(out, ",\"rescue_doctor_id\":");
    role_json(out, p->rescue_doctor);
    append(out, ",\"surgeon_id\":");
    role_json(out, p->surgeon);
    const struct task *round = active_patient_task(p->id, ROUND);
    const struct task *responsible = handoff_task(p->id);
    if (!responsible) responsible = active_aid(p->id);
    if (!responsible) responsible = active_transfer(p->id);
    if (!responsible) responsible = active_patient_task(p->id, WAITING_ROUND);
    if (!responsible) responsible = active_patient_task(p->id, CLINICAL_SUPPORT);
    if (!responsible) responsible = active_patient_task(p->id, TRIAGE_WORK);
    if (!responsible) responsible = round;
    if (!responsible) responsible = active_patient_task(p->id, NURSING_HELP);
    append(out, ",\"assigned_nurse_id\":");
    role_json(out, -(responsible && responsible->nurse ? responsible->nurse : p->observation.nurse));
    const struct observation *stay = &p->observation;
    int64_t at = care_time(stay->simulated);
    int64_t remaining = stay->active && stay->due > at ? stay->due - at : 0;
    append(out, ",\"condition_status\":\"%s\",\"observation\":{\"active\":%s,\"postoperative\":%s,"
           "\"simulated\":%s,\"elapsed_ms\":%" PRId64 ",\"remaining_ms\":%" PRId64 ",\"next_round_in_ms\":%" PRId64
           ",\"last_round_at_ms\":%" PRId64 ",\"last_round_ago_ms\":%" PRId64
           ",\"last_round_duration_ms\":%" PRId64 ",\"overdue\":%s,\"round_status\":",
           conditions[p->condition], stay->active ? "true" : "false", stay->postoperative ? "true" : "false",
           stay->simulated ? "true" : "false", stay->active ? at - stay->since : stay->due - stay->since, remaining,
           stay->active ? stay->next_round - at : 0, stay->last_round_at,
           stay->last_round_at ? now - stay->last_round_at : 0, stay->last_round_duration,
           stay->overdue && observing(p) ? "true" : "false");
    if (round) json_string(out, progresses[round->progress]);
    else append(out, "null");
    append(out, "},\"follow_up\":");
    if (p->follow_up.requested_at) {
        int doctor = p->follow_up.doctor;
        append(out, "{\"id\":%d,\"requested_ms\":%" PRId64 ",\"doctor\":",
               p->follow_up.sequence, p->follow_up.requested_at);
        role_json(out, doctor);
        append(out, ",\"stage\":\"%s\"}", doctor ? doctor_duties[doctor_jobs[doctor].duty] : "queued");
    } else append(out, "null");
    append(out, ",\"care_history\":[");
    unsigned first = p->care_count > CARE_EVENTS ? p->care_count - CARE_EVENTS : 0;
    for (unsigned i = first; i < p->care_count; ++i) {
        const struct care_entry *entry = &p->care_history[i % CARE_EVENTS];
        append(out, "%s{\"event\":\"%s\",\"at_ms\":%" PRId64 ",\"location\":\"%s\",\"actor\":",
               i == first ? "" : ",", entry->event, entry->at, locations[entry->location]);
        role_json(out, entry->actor);
        append(out, "}");
    }
    append(out, "]");
    append(out, ",\"observation_events\":[");
    int notices = 0;
    for (unsigned i = p->care_count; i > first && notices < 4; --i) {
        const struct care_entry *entry = &p->care_history[(i - 1) % CARE_EVENTS];
        if (strcmp(entry->event, "doctor_notified") && strcmp(entry->event, "deterioration_reported") &&
            strcmp(entry->event, "repeat_rescue") && strcmp(entry->event, "follow_up_requested") &&
            strcmp(entry->event, "assessment_critical")) continue;
        append(out, "%s{\"event\":\"%s\",\"ago_ms\":%" PRId64 ",\"actor\":",
               notices++ ? "," : "", entry->event, now - entry->at);
        role_json(out, entry->actor);
        append(out, "}");
    }
    append(out, "]");
}

static void patient_json(struct output *out, const struct patient *p)
{
    append(out, "{\"id\":%d,\"code\":\"%c%02d\",\"status\":\"%s\",\"location\":\"%s\","
           "\"simulated\":%s,\"auto_managed\":%s,\"ambulance\":%s,"
           "\"needs_er\":%s,\"needs_surgery\":%s,\"destination\":", p->id, case_prefix(p), p->number,
           statuses[p->status], locations[p->location], p->simulated ? "true" : "false",
           p->auto_managed ? "true" : "false", p->ambulance ? "true" : "false",
           p->needs_er ? "true" : "false", p->needs_surgery ? "true" : "false");
    if (p->destination < 0) append(out, "null");
    else json_string(out, locations[p->destination]);
    append(out, ",\"level\":%d,\"needs_bed\":%s,\"wait_seconds\":%" PRId64
           ",\"surgery_urgency\":%d,\"bed_order\":%d,\"timing\":",
           p->level, p->needs_bed ? "true" : "false", total_general_wait(p) / 1000,
           p->surgery_urgency, p->bed_order);
    timing_json(out, p);
    append(out, ",\"display_id\":");
    json_string(out, p->display);
    append(out, ",\"player\":%s,\"initial_level\":%d,\"sos_count\":%d,\"aging_count\":%d,"
           "\"visit_ms\":%" PRId64 ",\"call_sequence\":%d,\"called_room\":\"%s\"",
           phone_patient(p) ? "true" : "false", p->initial_level, p->sos_count, p->aging_count,
           (p->status == DISCHARGED ? p->departed : queue_clock) - p->entered,
           p->call_sequence, p->called_room ? locations[p->called_room] : "");
    append(out, ",\"owner\":");
    json_string(out, p->owner);
    const struct task *aid = active_aid(p->id);
    append(out, ",\"emergency_state\":\"%s\",\"previous_care\":\"%s\",\"symptoms\":",
           aid ? (aid->progress == ARRIVED ? "emergency_assessing" : "emergency_pending") : "",
           statuses[p->previous_care]);
    json_string(out, p->symptoms);
    append(out, ",\"seat\":%d,\"needs_stretcher\":%s,\"triage_arrived_at_ms\":%" PRId64
           ",\"triage_started_at_ms\":%" PRId64 ",\"trolley\":",
           p->seat, p->needs_stretcher ? "true" : "false", p->triage_arrived_at, p->triage_started_at);
    if (p->trolley) append(out, "\"T%02d\"", p->trolley);
    else append(out, "null");
    const char *posture = p->trolley || in_transport(p) || fixed_care_bed(p) ||
                          (p->ambulance && p->location == AMBULANCE_BAY) ?
        "lying" : !p->stopped_path.length && p->location == WAIT_A &&
            (p->status == TRIAGE || p->status == WAITING || p->status == WAIT_ER) ? "sitting" : "standing";
    append(out, ",\"posture\":\"%s\",\"waiting_for_stretcher\":", posture);
    const struct task *transfer = active_transfer(p->id);
    const char *reason = NULL;
    if (p->needs_stretcher && transfer && (transfer->progress == QUEUED || transfer->progress == SUSPENDED))
        reason = trolley_for_task(transfer, p) ? "staff" : "trolley";
    else if (p->ambulance && p->location == AMBULANCE_BAY && p->status == WAITING && !transfer)
        reason = available_bay(false) < 0 ? "bay" : "staff";
    else if (p->needs_stretcher && !p->trolley && !transfer && (p->status == WAITING || p->status == WAIT_ER))
        reason = !available_trolley() ? "trolley" :
            available_bay(p->needs_er) < 0 && (!p->needs_er || er_full()) ? "bay" : "staff";
    if (reason) json_string(out, reason);
    else append(out, "null");
    if (p->ambulance) append(out, ",\"ambulance_triaged\":%s,\"reception_task_id\":%d",
                             p->ambulance_triaged ? "true" : "false", p->reception_task);
    append(out, ",\"movement\":");
    movement_json(out, &p->movement);
    if (p->stopped_path.length)
        append(out, ",\"stop_position\":[%.4f,%.4f]", p->stopped_path.points[0].x, p->stopped_path.points[0].y);
    append(out, ",\"previous_movements\":[");
    for (int i = 0; i < p->previous_count; ++i) {
        const struct approach *approach = &p->previous[i];
        append(out, "%s{\"elapsed\":%" PRId64 ",\"movement\":",
               i ? "," : "", approach->elapsed);
        movement_json(out, &approach->movement);
        append(out, "}");
    }
    append(out, "]");
    care_json(out, p);
    append(out, "}");
}

static void checkpoint_json(struct output *out, const struct checkpoint *position)
{
    if (!position->active) {
        append(out, "null");
        return;
    }
    append(out, "{\"from\":\"%s\",\"to\":\"%s\",\"trolley\":%d,\"origin_trolley\":%d,"
           "\"elapsed_ms\":%" PRId64 ",\"origin_elapsed\":%" PRId64 ",\"transport\":%s,\"bedside\":%s,\"from_return\":%s}",
           locations[position->from], locations[position->to], position->trolley, position->origin_trolley,
           position->elapsed, position->origin_elapsed, position->transport ? "true" : "false",
           position->bedside ? "true" : "false", position->from_return ? "true" : "false");
}

static void point_json(struct output *out, struct point point)
{
    append(out, "[%.4f,%.4f]", point.x, point.y);
}

static void route_json(struct output *out, const struct route *route)
{
    append(out, "[");
    for (int i = 0; i < route->length; ++i) {
        if (i > 0) append(out, ",");
        point_json(out, route->points[i]);
    }
    append(out, "]");
}

static const char *task_wait_reason(const struct task *task)
{
    if (task->progress != QUEUED && task->progress != SUSPENDED) return NULL;
    const char *hold = dispatch_hold(task);
    if (hold) return hold;
    for (int i = 0; i < TASKS; ++i)
        if (tasks[i].progress == PARKING_CART && tasks[i].interrupted_by == task->id) return "safety_parking";
    const struct patient *p = patient_by_id(task->patient);
    if (task->kind == TRANSPORT && !trolley_for_task(task, p)) return "trolley";
    if (task->kind == CLINICAL_SUPPORT && p && p->status == WAIT_ER && er_full()) return "er_full_staff";
    return "staff";
}

static void critical_cases_json(struct output *out)
{
    struct waiting_queue queue = {0};
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        if (!p->id || p->status == DISCHARGED ||
            !(p->needs_er && p->confirmed_critical_at)) continue;
        const struct queue_wait *wait = &p->waits[ER_WAIT];
        queue.entries[queue.count++] = (struct waiting_entry){p, NULL, p->level, queue_elapsed(wait), wait->order};
    }
    qsort(queue.entries, queue.count, sizeof(queue.entries[0]), compare_specialist);
    bool full = er_full();
    append(out, ",\"critical_cases\":[");
    for (int i = 0; i < queue.count; ++i) {
        const struct waiting_entry *entry = &queue.entries[i];
        const struct patient *p = entry->patient;
        bool waiting = p->waits[ER_WAIT].active;
        const struct task *transfer = active_transfer(p->id);
        const char *reason = transfer ? task_wait_reason(transfer) : NULL;
        if (!transfer && waiting) {
            if (active_aid(p->id)) reason = "assessment";
            else if (full && (fixed_care_bed(p) || bay_location(p->location))) reason = "er_full";
            else {
                struct task request = {.kind = TRANSPORT, .patient = p->id, .location = p->location};
                if (!trolley_for_task(&request, p)) reason = "trolley";
                else if (full && available_bay(true) < 0) reason = "bay";
                else if (on_site_support(p)) reason = "support";
                else reason = "staff";
            }
        }
        append(out, "%s{\"patient_id\":%d,\"wait_ms\":%" PRId64 ",\"er_full\":%s,\"wait_reason\":",
               i ? "," : "", p->id, entry->elapsed, waiting && full ? "true" : "false");
        if (reason) json_string(out, reason);
        else append(out, "null");
        append(out, "}");
    }
    append(out, "]");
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
    int64_t elapsed = t->auto_managed ? sim.clock - t->queued_sim : now - t->created;
    if (t->arrived >= 0 && t->progress != SUSPENDED)
        elapsed = t->arrival_simulated && t->auto_managed ? t->arrival_at - t->queued_sim : t->arrived - t->created;
    append(out, ",\"wait_ms\":%" PRId64, elapsed > 0 ? elapsed : 0);
    append(out, ",\"suspended_nurse\":%d,\"interrupted_by\":%d,\"preempted_task\":%d,"
           "\"suspended_trolley\":%d,\"suspended_from\":\"%s\",\"suspended_at\":%" PRId64
           ",\"remaining_ms\":%" PRId64 ",\"safe_at\":%" PRId64 ",\"parking_simulated\":%s,"
           "\"waiting_support\":%s,\"handoff\":%s,\"redirect\":",
           t->suspended_nurse, t->interrupted_by, t->preempted_task, t->suspended_trolley,
           progresses[t->suspended_from], t->suspended_at, t->remaining_ms, t->safe_at,
           t->parking_simulated ? "true" : "false", t->waiting_support ? "true" : "false",
           t->handoff ? "true" : "false");
    checkpoint_json(out, &t->redirect);
    append(out, ",\"claimed\":%s,\"controlled\":%s,\"assigned_sim\":%" PRId64
           ",\"due\":%" PRId64 ",\"delay_ack\":%s", t->claimed ? "true" : "false",
           controlled(t) ? "true" : "false", t->assigned_sim, t->due, t->delay_ack ? "true" : "false");
    append(out, ",\"checkpoint\":");
    checkpoint_json(out, &t->checkpoint);
    const char *wait_reason = task_wait_reason(t);
    append(out, ",\"wait_reason\":");
    if (wait_reason) json_string(out, wait_reason);
    else append(out, "null");
    if (wait_reason && (!strcmp(wait_reason, "safe_transfer") || !strcmp(wait_reason, "triage_arrival"))) {
        const struct patient *p = patient_by_id(t->patient);
        const struct task *carrier = active_transfer(t->patient);
        append(out, ",\"pending_position\":");
        point_json(out, patient_point(p));
        append(out, ",\"carrier\":");
        if (carrier && carrier->nurse) append(out, "\"N%02d\"", carrier->nurse);
        else append(out, "null");
    }
    append(out, ",\"approach_ms\":%d,\"empty_leg_ms\":%d,\"approach\":", t->approach_ms, t->empty_leg_ms);
    if (t->progress == EN_ROUTE || t->progress == RESUMING || t->progress == ARRIVED)
        route_json(out, &t->approach);
    else append(out, "[]");
    append(out, ",\"from_return\":%s,\"origin_elapsed\":%" PRId64 ",\"arrival_ready\":%s",
           t->from_return ? "true" : "false", t->origin_elapsed,
           t->progress == EN_ROUTE && ready_for_nurse_arrival(t) ? "true" : "false");
    if (t->kind == TRANSPORT) {
        append(out, ",\"cart_origin\":");
        if (t->cart_origin) json_string(out, locations[t->cart_origin]);
        else append(out, "null");
        append(out, ",\"park_destination\":");
        if (t->progress == PARKING_CART || (t->progress == SUSPENDED && t->park_destination >= CP_1))
            json_string(out, locations[t->park_destination]);
        else append(out, "null");
        if (t->progress == PARKING_CART) {
            append(out, ",\"parking_ms\":%d,\"parking_path\":", t->parking_ms);
            route_json(out, &t->parking_path);
        }
        const char *phase = progresses[t->progress];
        const struct patient *p = patient_by_id(t->patient);
        bool pickup_ready = t->progress == EN_ROUTE && p && !t->return_only &&
                            (t->reception ? p->status == TRIAGE : reserved_transport(p)) && ready_for_pickup(t, p);
        bool delivery_ready = t->progress == PICKED_UP && care_time(t->arrival_simulated) - t->arrival_at >= walk_ms;
        if (t->progress == EN_ROUTE) {
            phase = care_time(t->route_simulated) < t->fetch_at ? "fetch_cart" :
                    travel_elapsed(t) < transfer_approach_ms(t) ? "to_patient" : "awaiting_pickup";
        } else if (t->progress == PICKED_UP) {
            phase = delivery_ready ? "awaiting_delivery" : "to_bed";
        }
        if (t->reception && t->progress == ARRIVED) phase = "ambulance_triage";
        append(out, ",\"reception\":%s,\"destination\":\"%s\",\"trolley\":",
               t->reception ? "true" : "false", locations[t->bed]);
        if (t->trolley) append(out, "\"T%02d\"", t->trolley);
        else append(out, "null");
        if (p && p->stopped_path.length && t->trolley && !t->return_only && t->progress < RETURNING) {
            struct route empty = cart_motion(t);
            struct point loaded[36];
            struct movement leg = {.from = t->location, .to = t->bed};
            int count = patient_path(loaded, p, &leg, true);
            append(out, ",\"cart_approach\":");
            route_json(out, &empty);
            append(out, ",\"loaded_path\":[");
            for (int i = 0; i < count; ++i) {
                if (i) append(out, ",");
                point_json(out, loaded[i]);
            }
            append(out, "]");
        }
        append(out, ",\"phase\":\"%s\",\"waiting_for_trolley\":%s,\"fetch_at\":%" PRId64
               ",\"reuse_trolley\":%s,\"return_only\":%s,\"pickup_ready\":%s,\"delivery_ready\":%s", phase,
               t->progress == QUEUED && !trolley_for_task(t, p) ? "true" : "false", t->fetch_at,
               t->reuse_trolley ? "true" : "false", t->return_only ? "true" : "false",
               pickup_ready ? "true" : "false", delivery_ready ? "true" : "false");
    }
    append(out, "}");
}

static void update_usage(void)
{
    int64_t delta = usage.last ? now - usage.last : 0;
    usage.last = now;
    usage.elapsed += delta;
    int busy[RESOURCE_METRICS] = {0};
    int limits[RESOURCE_METRICS] = {
        enabled_nurses, enabled_rooms + enabled_er + 1, enabled_er, 1, enabled_beds, enabled_trolleys
    };
    for (int i = 1; i <= enabled_nurses; ++i) {
        const struct task *task = nurse_task(i);
        if (!task) continue;
        ++busy[0];
        nurse_busy[i] += delta;
        if (i >= 6 && i <= 8 && priority(task) >= 3) reserve_routine_ms += delta;
    }
    for (int i = 0; i < enabled_rooms; ++i) if (rooms[i]) ++busy[1];
    for (int i = 0; i < enabled_er; ++i) if (procedures[i]) ++busy[2];
    busy[3] = procedures[ER_BEDS] != 0;
    busy[1] += busy[2] + busy[3];
    for (int doctor = 1; doctor <= CLINIC_ROOMS; ++doctor) {
        if (doctor_jobs[doctor].duty == DOCTOR_IDLE) continue;
        if (!clinic_occupant(doctor_location(doctor))) ++busy[1];
        if (doctor <= ROOMS) care_stats.paused_room_ms += delta;
    }
    for (int i = 0; i < enabled_beds; ++i) if (beds[i]) ++busy[4];
    for (int i = 0; i < enabled_trolleys; ++i) if (trolleys[i]) ++busy[5];
    for (int i = 0; i < RESOURCE_METRICS; ++i) {
        usage.busy[i] += delta * busy[i];
        usage.total[i] += delta * limits[i];
    }
    for (int i = 0; i < CLINIC_ROOMS; ++i) {
        int room = clinic_locations[i];
        if (!resource_enabled(room)) continue;
        usage.room_total[i] += delta;
        if (clinic_occupant(room)) usage.room_busy[i] += delta;
    }
    for (int i = 0; i < enabled_triage; ++i) {
        usage.triage_total[i] += delta;
        if (triage_at(TR_1 + i) || triage_patient(TR_1 + i)) usage.triage_busy[i] += delta;
    }
}

static void operations_json(struct output *out)
{
    static const char *const phases[] = {"reported", "queued", "preempted", "arrived", "assessed", "er_reserved",
                                         "er_transfer", "resuscitating", "or_reserved", "or_transfer",
                                         "surgery", "observation", "done"};
    append(out, ",\"emergencies\":[");
    const char *sep = "";
    for (int i = 0; i < RESCUE_REPORTS; ++i) {
        const struct rescue_report *r = &reports[i];
        if (!r->id) continue;
        const struct patient *p = patient_by_id(r->patient);
        const struct task *task = task_by_id(r->task);
        append(out, "%s{\"id\":%d,\"source\":\"%s\",\"location\":\"%s\",\"level\":%d,"
               "\"priority\":%d,\"nurse\":%d,\"trolley\":%d,\"preempted_task\":%d,"
               "\"wait_seconds\":%" PRId64 ",\"resource_wait\":%s,\"patient\":",
               sep, r->id, sources[r->source], locations[r->origin], r->level, r->priority,
               r->nurse, r->trolley, r->preempted,
               ((r->at[NURSE_ARRIVED] ? r->at[NURSE_ARRIVED] : now) - r->at[REPORTED]) / 1000,
               ((task && task->progress == QUEUED) || (p && p->status == WAIT_ER)) ? "true" : "false");
        if (r->number) append(out, "\"%c%02d\"", r->simulated ? 'S' : 'P', r->number);
        else append(out, "null");
        append(out, ",\"stage\":\"%s\",\"destination\":",
               r->at[RESOLVED] ? "done" : p && (p->needs_er || r->at[ER_HELD]) ? statuses[p->status] :
               task ? progresses[task->progress] : "queued");
        if (r->destination >= 0) json_string(out, locations[r->destination]);
        else append(out, "null");
        append(out, ",\"timeline\":{");
        const char *step_sep = "";
        for (int j = 0; j < RESCUE_STEPS; ++j) {
            if (!r->at[j]) continue;
            append(out, "%s\"%s\":%" PRId64, step_sep, phases[j], r->at[j] - r->at[REPORTED]);
            step_sep = ",";
        }
        append(out, "}}");
        sep = ",";
    }
    append(out, "],\"triage_stations\":[");
    int waiting = 0;
    struct waiting_queue triage = {0};
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        if (!p->id || p->status != TRIAGE || p->ambulance) continue;
        ++waiting;
        if (!active_aid(p->id)) triage.entries[triage.count++].patient = p;
    }
    qsort(triage.entries, triage.count, sizeof(triage.entries[0]), compare_general);
    for (int i = 0; i < TRIAGE_STATIONS; ++i) {
        const struct task *task = triage_at(TR_1 + i);
        const struct patient *p = task ? patient_by_id(task->patient) : triage_patient(TR_1 + i);
        int64_t elapsed = task && task->arrived >= 0 ?
            (task->arrival_simulated ? sim.clock : now) - task->arrival_at : 0;
        append(out, "%s{\"location\":\"%s\",\"nurse\":%d,\"status\":\"%s\","
               "\"waiting_count\":%d,\"elapsed_seconds\":%" PRId64 ",\"utilization\":%.4f,\"next_patient\":",
               i ? "," : "", locations[TR_1 + i], task ? task->nurse : 0,
               i >= enabled_triage ? "disabled" : task ? progresses[task->progress] : p ? "held_transfer" : "available",
               waiting, elapsed / 1000, usage.triage_total[i] ?
               (double)usage.triage_busy[i] / usage.triage_total[i] : 0.0);
        clinic_case_json(out, i < enabled_triage && i < triage.count ? triage.entries[i].patient : NULL);
        append(out, ",\"patient\":");
        clinic_case_json(out, p);
        append(out, "}");
    }
    append(out, "],\"observation_queue\":[");
    int oldest = 0;
    sep = "";
    for (;;) {
        const struct patient *next_bed = NULL;
        for (int i = 0; i < PATIENTS; ++i) {
            const struct patient *p = &patients[i];
            if ((p->status == WAIT_BED || p->status == WAIT_RECOVERY) && p->bed_order > oldest &&
                (!next_bed || p->bed_order < next_bed->bed_order)) next_bed = p;
        }
        if (!next_bed) break;
        oldest = next_bed->bed_order;
        append(out, "%s{\"patient\":", sep);
        clinic_case_json(out, next_bed);
        append(out, ",\"status\":\"%s\"}", statuses[next_bed->status]);
        sep = ",";
    }
    append(out, "],\"performance\":{\"elapsed_ms\":%" PRId64 ",\"visits_done\":%d,"
           "\"resumed\":%d,\"max_wait_ms\":%" PRId64 ",\"max_response_ms\":%" PRId64
           ",\"transfer_count\":%d,\"transfer_wait_ms\":%" PRId64 ",\"levels\":[",
           usage.elapsed, stats[0].visits_done + stats[1].visits_done, stats[0].resumed + stats[1].resumed,
           stats[0].max_wait > stats[1].max_wait ? stats[0].max_wait : stats[1].max_wait,
           stats[0].max_response > stats[1].max_response ? stats[0].max_response : stats[1].max_response,
           stats[0].transfer_count + stats[1].transfer_count, stats[0].transfer_wait + stats[1].transfer_wait);
    for (int i = 0; i < 5; ++i)
        append(out, "%s{\"count\":%d,\"wait_ms\":%" PRId64 "}", i ? "," : "",
               stats[0].level_count[i] + stats[1].level_count[i], stats[0].level_wait[i] + stats[1].level_wait[i]);
    append(out, "],\"utilization\":[");
    for (int i = 0; i < RESOURCE_METRICS; ++i)
        append(out, "%s%.4f", i ? "," : "", usage.total[i] ? (double)usage.busy[i] / usage.total[i] : 0.0);
    append(out, "]}");
}

static const struct patient *scenario_case(int id)
{
    const struct patient *p = patient_by_id(id);
    if (p) return p;
    for (unsigned i = 0; id > 0 && i < CARE_ARCHIVE; ++i)
        if (discharged_archive[i].id == id) return &discharged_archive[i];
    return NULL;
}

static const struct patient *current_scenario_case(int stage)
{
    const struct patient *fallback = NULL;
    for (int i = 0; i < NURSES; ++i) {
        const struct patient *p = scenario_case(presentation.cases[stage - 1][i]);
        if (!p) continue;
        if (!fallback) fallback = p;
        if ((stage == 3 && p->level == 5) || (stage == 5 && p->ambulance) ||
            (stage == 7 && observing(p)) || (stage == 6 && p->status == WAIT_ER)) return p;
    }
    for (int i = 0; i < PATIENTS; ++i) {
        const struct patient *p = &patients[i];
        if (p->id && ((stage == 7 && observing(p)) ||
            (stage == 5 && p->ambulance && (!fallback || p->id > fallback->id)))) return p;
    }
    return fallback;
}

static bool demo_clinics_busy(void)
{
    for (int i = 0; i < enabled_rooms; ++i) {
        const struct patient *p = patient_by_id(rooms[i]);
        if (!p || p->status != CONSULTING) return false;
    }
    return true;
}

static struct patient *demo_observation_patient(void)
{
    struct patient *p = patient_by_id(presentation.cases[presentation.stage - 1][0]);
    return p && observing(p) && p->primary_doctor ? p : NULL;
}

static int demo_ward_count(void)
{
    return enabled_beds < DEMO_WARD_LIMIT ? enabled_beds : DEMO_WARD_LIMIT;
}

static bool demo_ward_admitted(void)
{
    for (int i = 0; i < demo_ward_count(); ++i) {
        const struct patient *p = patient_by_id(presentation.cases[6][i]);
        if (!p || !observing(p) || !p->observation.active || !p->primary_doctor ||
            beds[p->location - BED_1] != p->id) return false;
    }
    return true;
}

static bool demo_ward_round_underway(void)
{
    for (int i = 0; i < demo_ward_count(); ++i) {
        const struct task *round = active_patient_task(presentation.cases[6][i], ROUND);
        if (round && round->nurse && round->progress == ARRIVED) return true;
    }
    return false;
}

static bool emergency_waiting_in_bay(void)
{
    for (int i = 0; i < WAITING_BAYS; ++i) {
        const struct patient *p = patient_by_id(waiting_bays[i]);
        if (p && p->location == WB_1 + i && p->status == WAIT_ER && p->trolley) return true;
    }
    return false;
}

static const char *demo_waiting(void)
{
    int stage = presentation.stage;
    if (stage >= 1 && stage <= 3) {
        if (stage == 1 && !demo_observation_patient()) return "observation";
        if (!demo_clinics_busy()) return "clinic";
        const struct waiting_queue queue = collect_waiting(GENERAL_WAIT);
        bool can_prepare_peer = stage == 3 && enabled_triage > 1 && aging_interval * 1000 > walk_ms + 5000;
        if (queue.count < (can_prepare_peer ? 3 : 2)) return "queue";
        if (stage == 2 && queue.entries[0].priority == queue.entries[queue.count - 1].priority) return "queue";
        if (stage == 3) {
            for (int i = 0; i < queue.count; ++i)
                if (queue.entries[i].patient->level == 5 && queue.entries[i].priority == 5 && !queue.entries[i].hold)
                    return NULL;
            return "aging";
        }
    } else if (stage == 4) {
        const struct task request = {.kind = AID, .location = WAIT_A};
        if (free_nurse(0, NULL)) return "nurses";
        const struct task *candidate = preemptible_task(&request, false);
        const struct patient *waiting = patient_by_id(presentation.focus_patient);
        if (!waiting || waiting->status != WAITING || waiting->location != WAIT_A ||
            active_aid(waiting->id)) return "queue";
        if (!candidate || candidate->progress != RETURNING || !candidate->trolley ||
            trolleys[candidate->trolley - 1] != candidate->id) return "preemptible";
    } else if (stage == 5) {
        if (!available_trolley()) return "trolley";
        if (!free_nurse(0, NULL)) return "staff";
    } else if (stage == 6) {
        for (int i = 0; i < enabled_er; ++i) {
            const struct patient *p = patient_by_id(procedures[i]);
            if (!p || p->status != RESUSCITATING) return "er";
        }
        if (!critical_waiting) return "er";
        if (enabled_trolleys > enabled_er && enabled_nurses > enabled_er + 1 &&
            !emergency_waiting_in_bay()) return "er_bay";
    } else if (stage == 7) {
        if (!demo_ward_admitted()) return "observation";
        for (int i = 0; i < demo_ward_count(); ++i)
            if (!patient_by_id(presentation.cases[6][i])->observation.next_round) return "round";
        const struct patient *p = patient_by_id(presentation.focus_patient);
        if (!p || p->condition != STABLE || active_aid(p->id)) return "observation";
        if (!demo_ward_round_underway()) return "round";
    } else if (stage == 8 && congestion.level != GREEN) return "load";
    return NULL;
}

static void presentation_json(struct output *out)
{
    int stage = presentation.stage;
    if (!stage) {
        append(out, "{\"stage\":0,\"ready\":false,\"cases\":[]}");
        return;
    }
    const struct patient *target = current_scenario_case(stage);
    if (presentation.focus_patient) target = scenario_case(presentation.focus_patient);
    const struct task *task = task_by_id(presentation.tracked_task[stage - 1]);
    if (task && task->patient) target = scenario_case(task->patient);
    if (!task && target) {
        task = active_transfer(target->id);
        if (!task) task = active_aid(target->id);
        if (!task) task = active_patient_task(target->id, ROUND);
        if (!task && stage == 5) task = task_by_id(target->reception_task);
    }
    const char *waiting = NULL;
    if (!sim.configured) waiting = "initialize";
    else if (stage == 2 || stage == 3) {
        int occupied = 0;
        for (int i = 0; i < enabled_rooms; ++i)
            if (rooms[i]) ++occupied;
        struct waiting_queue queue = collect_waiting(GENERAL_WAIT);
        if (occupied < enabled_rooms) waiting = "clinic";
        else if (queue.count < 2) waiting = "queue";
        else if (stage == 3) {
            bool older = false;
            for (int i = 0; i < queue.count; ++i)
                if (queue.entries[i].patient->level == 5 && !queue.entries[i].hold) {
                    if ((!target || target->status != WAITING)) target = queue.entries[i].patient;
                    older = true;
                    break;
                }
            if (!older) waiting = "aging";
        }
    } else if (stage == 4) {
        const struct task request = {.kind = AID, .location = WAIT_A};
        const struct task *candidate = preemptible_task(&request, false);
        if (free_nurse(0, NULL)) waiting = "nurses";
        else if (!candidate) waiting = "preemptible";
        else if (!task) task = candidate;
    } else if (stage == 5) {
        if (!available_trolley() && (!task || !task->trolley)) waiting = "trolley";
        else if (!free_nurse(0, NULL) && (!task || !task->nurse)) waiting = "staff";
    } else if (stage == 6 && !critical_waiting) waiting = "er";
    else if (stage == 7) {
        if (!target || !observing(target)) waiting = "observation";
        else if (active_aid(target->id)) waiting = "assessment";
    } else if (stage == 8 && !presentation.prepared[stage - 1] && !sim.running) {
        waiting = "initialize";
    }
    if (presentation.formal) waiting = presentation.started ? NULL : demo_waiting();
    if (!presentation.formal && task && (task->progress == QUEUED || task->progress == SUSPENDED) && task_wait_reason(task))
        waiting = task_wait_reason(task);
    if (!target && task && task->patient) target = scenario_case(task->patient);
    append(out, "{\"formal\":%s,\"stage\":%d,\"initialized\":%s,\"ready\":%s,\"started\":%s,\"waiting\":",
           presentation.formal ? "true" : "false", stage, presentation.prepared[stage - 1] ? "true" : "false", waiting ? "false" : "true",
           presentation.started ? "true" : "false");
    if (waiting) json_string(out, waiting);
    else append(out, "null");
    append(out, ",\"result\":{\"patient_id\":%d,\"task_id\":%d,\"patient_stage\":",
           target ? target->id : 0, task ? task->id : 0);
    if (target) json_string(out, statuses[target->status]);
    else append(out, "null");
    append(out, ",\"task_stage\":");
    if (task) json_string(out, progresses[task->progress]);
    else append(out, "null");
    append(out, ",\"patient_code\":");
    if (target) append(out, "\"%c%02d\"", case_prefix(target), target->number);
    else append(out, "null");
    append(out, ",\"nurse\":%d,\"trolley\":%d,\"preempted_task\":%d,\"reassignments\":%d,\"response_ms\":%" PRId64,
           task ? task->nurse : 0, task ? task->trolley : 0, task ? task->preempted_task : 0,
           task ? task->reassignments : 0, task && task->arrived >= 0 ? task->arrived - task->created : -1);
    if (stage == 2 && presentation.focus_patient)
        append(out, ",\"effective_priority\":%d,\"wait_ms\":%" PRId64,
               presentation.called_priority, presentation.called_wait_ms);
    else if (target && target->waits[GENERAL_WAIT].active)
        append(out, ",\"effective_priority\":%d,\"wait_ms\":%" PRId64,
               effective_priority(target->level, queue_elapsed(&target->waits[GENERAL_WAIT])),
               queue_elapsed(&target->waits[GENERAL_WAIT]));
    append(out, "},\"cases\":[");
    const char *sep = "";
    for (int i = 0; i < NURSES; ++i) {
        const struct patient *p = scenario_case(presentation.cases[stage - 1][i]);
        if (!p) continue;
        append(out, "%s{\"id\":%d,\"code\":\"%c%02d\"}", sep, p->id, case_prefix(p), p->number);
        sep = ",";
    }
    append(out, "]}");
}

static void controller_json(struct output *out)
{
    const char *const modes[] = {"manual", "patrol", "tracking"};
    const char *const gpio[] = {"disabled", "edge", "polling", "error"};
    const char *const sources[] = {"pc", "virtual", "gpio"};
    const char *const actions[] = {"press", "release", "repeat"};
    struct point at = reaper_position();
    append(out, "{\"enabled\":%s,\"gpio\":\"%s\",\"visible\":%s,\"mode\":\"%s\","
           "\"x\":%.3f,\"y\":%.3f,\"from\":[%.3f,%.3f],\"to\":[%.3f,%.3f],"
           "\"move_at\":%" PRId64 ",\"move_ms\":%" PRId64 ",\"direction\":\"%s\","
           "\"target\":%d,\"attack_target\":%d,\"attack_state\":\"%s\","
           "\"attack_event_id\":%" PRIu64 ",\"attack_at\":%" PRId64 ",\"attack_ms\":%d,"
           "\"cooldown_until\":%" PRId64 ",\"hit_patient\":%d,\"hit_until\":%" PRId64 ","
           "\"result\":\"%s\",\"attack_result\":\"%s\",\"attacks\":%u,\"hits\":%u,\"deteriorations\":%u,"
           "\"waiting\":%u,\"completed\":%u,\"response_ms\":%" PRId64 ",\"responded\":%u,\"last_key\":",
           controller_demo ? "true" : "false", gpio[keypad_status], reaper.visible ? "true" : "false",
           modes[reaper.mode], at.x, at.y, reaper.from.x, reaper.from.y, reaper.to.x, reaper.to.y,
           reaper.move_at, reaper.move_ms, reaper.facing_left ? "west" : "east", reaper.selected,
           reaper.attack_target, reaper.swinging ? "swinging" : "idle", reaper.attack_event_id, reaper.swing_at,
           reaper.swing_ms, reaper.cooldown_until, reaper.hit_patient, reaper.hit_until,
           reaper.result, reaper.attack_result, reaper.attacks, reaper.hits, reaper.deteriorations, reaper.waiting, reaper.completed,
           reaper.response_ms, reaper.responded);
    if (last_key.event_id)
        append(out, "{\"key\":\"%c\",\"source\":\"%s\",\"action\":\"%s\",\"timestamp\":%" PRId64 ",\"event_id\":%" PRIu64 "}",
               last_key.key, sources[last_key.source], actions[last_key.action], last_key.timestamp, last_key.event_id);
    else append(out, "null");
    append(out, "}");
}

static void reaper_monitor_json(struct output *out)
{
    append(out, ",\"reaper_revealed\":%s", reaper.revealed ? "true" : "false");
    if (!presentation.stage || !reaper.revealed) return;
    append(out, ",\"reaper_monitor\":{\"summoned_at\":%" PRId64 ",\"events\":[", reaper.summoned_at);
    for (unsigned i = 0; i < reaper_log_count && i < EVENTS; ++i) {
        unsigned id = reaper_log_count - i;
        const struct reaper_entry *event = &reaper_log[(id - 1) % EVENTS];
        append(out, "%s{\"id\":%u,\"time\":%" PRId64 ",\"kind\":\"%s\",\"patient_id\":%d,"
               "\"task_id\":%d,\"nurse_id\":%d,\"message\":",
               i ? "," : "", id, event->at, event->kind, event->patient, event->task, event->nurse);
        json_string(out, event->message);
        append(out, "}");
    }
    append(out, "]}");
}

static double urgency_weight(int level)
{
    return level >= 1 && level <= 5 ? (6 - level) / 5.0 : .4;
}

static void update_congestion(void)
{
    queue_size = critical_waiting = 0;
    load.oldest_ms = 0;
    load.urgency = 0;
    bool full = er_full();
    for (int i = 0; i < PATIENTS; ++i) {
        const struct patient *p = &patients[i];
        if (!p->id) continue;
        if (p->status == TRIAGE || ((p->status == WAIT_BED || p->status == WAIT_RECOVERY) && p->bed_order)) {
            ++queue_size;
            load.urgency += urgency_weight(p->status == TRIAGE ? 0 : p->level);
            load.oldest_ms = (int64_t)fmax(load.oldest_ms, queue_clock - p->resource_wait_since);
        }
        for (int kind = 0; kind < WAITING_KINDS; ++kind) {
            if (p->status != queue_status[kind] &&
                !((p->status == BAY_RESERVED || p->status == MOVING_BAY) && p->waits[kind].active)) continue;
            ++queue_size;
            load.oldest_ms = (int64_t)fmax(load.oldest_ms, queue_elapsed(&p->waits[kind]));
            load.urgency += urgency_weight(kind == OR_WAIT ? p->surgery_urgency : p->level);
            if (kind == ER_WAIT && full && p->needs_er) ++critical_waiting;
        }
    }

    load.pressure = 50 * fmin(1, (double)queue_size / load_queue_reference) +
                    30 * fmin(1, load.oldest_ms / (load_wait_seconds * 1000.0)) +
                    20 * fmin(1, load.urgency / load_queue_reference);
    int enabled[] = {enabled_nurses, enabled_rooms, enabled_er, enabled_beds, enabled_trolleys};
    memcpy(load.enabled, enabled, sizeof(enabled));
    memset(load.used, 0, sizeof(load.used));
    for (int i = 1; i <= enabled_nurses; ++i) load.used[LOAD_NURSES] += nurse_task(i) != NULL;
    for (int i = 0; i < enabled_rooms; ++i) load.used[LOAD_ROOMS] += rooms[i] != 0;
    for (int i = 0; i < enabled_er; ++i) load.used[LOAD_ER] += procedures[i] != 0;
    for (int i = 0; i < enabled_beds; ++i) load.used[LOAD_BEDS] += beds[i] != 0;
    for (int i = 0; i < enabled_trolleys; ++i) load.used[LOAD_TROLLEYS] += trolleys[i] != 0;
    const int weights[] = {25, 20, 20, 10, 10};
    load.score = .15 * load.pressure;
    for (int i = 0; i < LOAD_RESOURCES; ++i)
        load.score += (double)weights[i] * load.used[i] / load.enabled[i];
    load.score_level = congestion_threshold(load.score, 50, 80);
    load.queue_level = congestion_threshold(queue_size, yellow_threshold, red_threshold);
    enum congestion_level next = load.score_level > load.queue_level ? load.score_level : load.queue_level;

    load.clock = sim.configured ? sim.clock : queue_clock;
    if (load.clock >= congestion_last) congestion_duration[congestion.level] += load.clock - congestion_last;
    congestion_last = load.clock;
    enum congestion_level before = congestion.level;
    congestion_update(&congestion, next, critical_waiting > 0, load.clock, up_ms, down_ms);
    if (before != congestion.level) record_event("congestion", "%s｜負載 %.1f%%｜候診 %d｜急救床等待 %d",
        (const char *[]){"GREEN", "YELLOW", "RED"}[congestion.level], load.score, queue_size, critical_waiting);
    if (before != RED && congestion.level == RED)
        buzzer_submit(BUZZER_RED, history_count, BUZZER_SCENARIO(presentation.stage));
    atomic_store(&led_level, congestion.level);
}

static void load_json(struct output *out)
{
    const char *const levels[] = {"GREEN", "YELLOW", "RED"};
    const char *const names[] = {"nurses", "rooms", "er", "beds", "trolleys"};
    int64_t pending_ms = congestion.pending == congestion.level ? 0 :
        (congestion.pending > congestion.level ? up_ms : down_ms) - (load.clock - congestion.since);
    append(out, ",\"resource_load\":{\"score\":%.4f,\"queue_pressure\":%.4f,\"queue\":%d,"
           "\"oldest_wait_ms\":%" PRId64 ",\"urgency_demand\":%.2f,\"queue_reference\":%d,\"wait_reference_seconds\":%d,"
           "\"state\":\"%s\",\"score_state\":\"%s\",\"queue_state\":\"%s\",\"pending_state\":\"%s\","
           "\"hysteresis_remaining_ms\":%" PRId64 ",\"er_full\":%s,\"critical_waiting\":%d,\"resources\":{",
           load.score, load.pressure, queue_size, load.oldest_ms, load.urgency, load_queue_reference, load_wait_seconds,
           levels[congestion.level], levels[load.score_level], levels[load.queue_level], levels[congestion.pending],
           pending_ms, er_full() ? "true" : "false", critical_waiting);
    for (int i = 0; i < LOAD_RESOURCES; ++i)
        append(out, "%s\"%s\":{\"used\":%d,\"enabled\":%d,\"utilization\":%.4f}", i ? "," : "",
               names[i], load.used[i], load.enabled[i], (double)load.used[i] / load.enabled[i]);
    append(out, "}}");
}

int core_led_level(void)
{
    return atomic_load(&led_level);
}

static void snapshot(struct output *out)
{
    update_congestion();
    append(out, "{\"instance\":\"%s\",\"revision\":%d,\"scene\":%d,"
           "\"clock_ms\":%" PRId64 ",\"walk_ms\":%d,\"simulation\":",
           instance, revision, scene, now, walk_ms);
    simulation_json(out);
    unsigned completed = atomic_load(&processed);
    append(out, ",\"event_queue\":{\"enqueued\":%u,\"processed\":%u},\"ack_timeout\":%d",
           atomic_load(&enqueued), completed, ack_timeout);
    load_json(out);
    append(out, ",\"access\":{\"registration\":%s,\"guests\":%s},\"offers\":[",
           registration_open ? "true" : "false", guests_open ? "true" : "false");
    if (sim.running && manual_available()) {
        int rank = claim_rank();
        const char *sep = "";
        for (int i = 0; i < TASKS; ++i) {
            const struct task *t = &tasks[i];
            if (!offer_task(t) || priority(t) != rank) continue;
            append(out, "%s{\"id\":%d,\"lease\":%d,\"kind\":\"%s\",\"patient_id\":%d,"
                   "\"destination\":\"%s\",\"priority\":%d}", sep, t->id, t->lease, kinds[t->kind],
                   t->patient, locations[t->kind == TRANSPORT ? t->bed : t->location], rank);
            sep = ",";
        }
        for (int i = 0; i < PATIENTS; ++i) {
            const struct patient *p = &patients[i];
            if (!offer_triage(p) || priority(&(struct task){.kind=TRIAGE_WORK,.patient=p->id}) != rank) continue;
            for (int station = TR_1; station < TR_1 + enabled_triage; ++station) {
                if (triage_at(station) || triage_patient(station)) continue;
                append(out, "%s{\"id\":%d,\"lease\":0,\"kind\":\"triage\",\"patient_id\":%d,"
                       "\"destination\":\"%s\",\"priority\":%d}", sep, p->id, p->id, locations[station], rank);
                sep = ",";
            }
        }
    }
    append(out, "]");
    append(out, ",\"ambulance_arrivals\":[");
    const char *arrival_sep = "";
    for (int i = 0; i < PATIENTS; ++i) {
        const struct patient *p = &patients[i];
        if (!p->id || !p->ambulance || sim.clock - p->ambulance_at >= 4000) continue;
        append(out, "%s{\"patient_id\":%d,\"at_ms\":%" PRId64 "}", arrival_sep, p->id, p->ambulance_at);
        arrival_sep = ",";
    }
    append(out, "],\"presentation\":");
    presentation_json(out);
    const char *const levels[] = {"GREEN", "YELLOW", "RED"};
    append(out, ",\"congestion\":{\"state\":\"%s\",\"queue\":%d,\"critical_waiting\":%d,"
           "\"changed_ms\":%" PRId64 ",\"yellow\":%d,\"red\":%d,\"duration_ms\":[%" PRId64 ",%" PRId64 ",%" PRId64 "]},\"nurse_metrics\":{"
           "\"cross_role\":%u,\"reserve_routine_ms\":%" PRId64 ",\"staff\":[",
           levels[congestion.level], queue_size, critical_waiting, congestion.changed,
           yellow_threshold, red_threshold, congestion_duration[0], congestion_duration[1], congestion_duration[2],
           cross_role, reserve_routine_ms);
    for (int i = 1; i <= enabled_nurses; ++i)
        append(out, "%s{\"id\":\"N%02d\",\"busy_ms\":%" PRId64 ",\"assignments\":%u}",
               i == 1 ? "" : ",", i, nurse_busy[i], nurse_assignments[i]);
    append(out, "]},\"controller\":");
    controller_json(out);
    reaper_monitor_json(out);
    append(out, ",\"care_settings\":{\"round_interval\":%d,\"round_min\":%d,\"round_max\":%d,"
           "\"observation_min\":%d,\"observation_max\":%d,\"postoperative_min\":%d,\"postoperative_max\":%d,"
           "\"abnormal_rate\":%d,\"surgery_rate\":%d}", care_settings.round_interval, care_settings.round_min,
           care_settings.round_max, care_settings.observation_min, care_settings.observation_max,
           care_settings.postoperative_min, care_settings.postoperative_max, care_settings.abnormal_rate,
           care_settings.surgery_rate);
    append(out, ",\"care_statistics\":{\"rounds\":%d,\"overdue\":%d,\"reviews\":%d,"
           "\"interruptions\":%d,\"resumes\":%d,\"repeat_er\":%d,\"round_delay_ms\":%" PRId64
           ",\"round_starts\":%d,\"review_response_ms\":%" PRId64 ",\"review_arrivals\":%d,"
           "\"paused_room_ms\":%" PRId64 ",\"observation_ms\":%" PRId64 ",\"observation_count\":%d,"
           "\"postoperative_ms\":%" PRId64 ",\"postoperative_count\":%d,"
           "\"er_wait_ms\":%" PRId64 ",\"er_wait_count\":%d,\"or_wait_ms\":%" PRId64 ",\"or_wait_count\":%d}",
           care_stats.rounds, care_stats.overdue, care_stats.reviews, care_stats.interruptions, care_stats.resumes,
           care_stats.repeat_er, care_stats.round_delay, care_stats.round_starts, care_stats.review_response,
           care_stats.review_arrivals, care_stats.paused_room_ms, care_stats.stay_duration[0],
           care_stats.stays[0], care_stats.stay_duration[1], care_stats.stays[1],
           care_stats.specialist_wait[0], care_stats.specialist_wait_count[0],
           care_stats.specialist_wait[1], care_stats.specialist_wait_count[1]);
    append(out, ",\"capacity\":{\"nurses\":%d,\"doctors\":%d,\"er\":%d,\"triage\":%d,"
           "\"beds\":%d,\"trolleys\":%d}", enabled_nurses, enabled_rooms, enabled_er, enabled_triage,
           enabled_beds, enabled_trolleys);
    append(out, ",\"attendance\":{\"phone_registered\":%d,\"system_generated\":%d}",
           phone_registrations, sim.spawned);
    append(out, ",\"clinic_schedule\":");
    clinic_schedule_json(out);
    critical_cases_json(out);
    operations_json(out);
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
    append(out, "],\"care_archive\":[");
    unsigned archived = archived_count < CARE_ARCHIVE ? archived_count : CARE_ARCHIVE;
    for (unsigned i = 0; i < archived; ++i) {
        const struct patient *p = &discharged_archive[(archived_count - 1 - i) % CARE_ARCHIVE];
        append(out, "%s{\"id\":%d,\"code\":\"%c%02d\",\"status\":\"discharged\"", i ? "," : "",
               p->id, case_prefix(p), p->number);
        care_json(out, p);
        append(out, "}");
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
        append(out, "%s{\"location\":\"R%d\",\"doctor\":\"D%02d\",\"patient_id\":%d,\"enabled\":%s}",
               i ? "," : "", i + 1, i + 1, rooms[i], i < enabled_rooms ? "true" : "false");
    append(out, "],\"beds\":[");
    for (int i = 0; i < BEDS; ++i) {
        const struct patient *p = patient_by_id(beds[i]);
        append(out, "%s{\"location\":\"%s\",\"patient_id\":%d,\"status\":\"%s\"}", i ? "," : "",
               locations[BED_1 + i], beds[i], i >= enabled_beds ? "disabled" :
               !p ? "available" : p->location == BED_1 + i ? "occupied" : "reserved");
    }
    append(out, "],\"waiting_bays\":[");
    for (int i = 0; i < WAITING_BAYS; ++i) {
        const struct patient *p = patient_by_id(waiting_bays[i]);
        const char *status = !p ? "available" : p->location != WB_1 + i ? "reserved" :
            p->needs_er ? "emergency" : "occupied";
        append(out, "%s{\"location\":\"%s\",\"patient_id\":%d,\"status\":\"%s\"}",
               i ? "," : "", locations[WB_1 + i], waiting_bays[i], status);
    }
    append(out, "],\"trolleys\":[");
    for (int i = 0; i < TROLLEYS; ++i) {
        const struct task *task = task_by_id(trolleys[i]);
        const struct patient *p = patient_by_id(trolleys[i] < 0 ? -trolleys[i] : task ? task->patient : 0);
        int berth = corridor_carts[i].bay;
        const char *status = i >= enabled_trolleys ? "disabled" :
            task && task->progress != PARKING_CART && berth ? "parked_corridor" :
            !task ? (!p ? "available" : bay_location(p->location) ? "occupied_waiting" : "occupied_consultation") :
            task->progress == RETURNING || task->progress == PARKING_CART ? "returning" :
            task->progress == PICKED_UP ? "transporting" :
            task->reception && task->progress == ARRIVED ? "occupied_ambulance" :
            task->progress == EN_ROUTE || task->progress == RESUMING ?
                (task->reuse_trolley && p ? (bay_location(p->location) ? "occupied_waiting" : "occupied_consultation") :
                 care_time(task->route_simulated) < task->fetch_at ? "fetching" : "to_patient") : "reserved";
        append(out, "%s{\"id\":\"T%02d\",\"task_id\":%d,\"patient_id\":%d,\"status\":\"%s\",\"location\":",
               i ? "," : "", i + 1, task ? task->id : 0, p ? p->id : 0, status);
        json_string(out, locations[berth ? berth : p && (!task || task->reuse_trolley ||
                    (task->reception && task->progress == ARRIVED)) ? p->location : PARKING]);
        append(out, ",\"parking_task_id\":%d}", corridor_carts[i].original_task);
    }
    append(out, "],\"corridor_bays\":[");
    for (int i = 0; i < CORRIDOR_BAYS; ++i) {
        int bay = CP_1 + i;
        append(out, "%s{\"location\":\"%s\",\"point\":", i ? "," : "", locations[bay]);
        point_json(out, trolley_point(bay));
        append(out, "}");
    }
    append(out, "],\"resources\":[{\"location\":\"ER\",\"status\":\"%s\"},"
           "{\"location\":\"OR\",\"status\":\"%s\"}",
           procedures[0] || procedures[1] ? "busy" : "standby", procedures[2] ? "busy" : "standby");
    for (int i = 0; i < PROCEDURES; ++i) {
        int location = ER_1 + i;
        const struct patient *p = patient_by_id(procedures[i]);
        const char *status = !resource_enabled(location) ? "disabled" : !p ? "available" :
            p->location != location ? "reserved" :
            p->status == RESUSCITATING ? "resuscitating" : p->status == OPERATING ? "surgery" : "occupied";
        const struct task *nurse = p ? patient_task(p->id, CLINICAL_SUPPORT) : NULL;
        append(out, ",{\"location\":\"%s\",\"doctor\":\"D%02d\",\"patient_id\":%d,"
               "\"status\":\"%s\",\"nurse\":", locations[location], ROOMS + i + 1, procedures[i], status);
        if (nurse && nurse->progress != DONE && nurse->location == location && nurse->nurse)
            append(out, "\"N%02d\"", nurse->nurse);
        else append(out, "null");
        append(out, ",\"support_ready\":%s,\"doctor_ready\":%s}",
               procedure_support_ready(nurse, location) ? "true" : "false",
               specialist_has_arrived(location) && doctor_jobs[ROOMS + i + 1].duty == DOCTOR_IDLE ? "true" : "false");
    }
    append(out, "],\"staff\":[");
    for (int i = 1; i <= NURSES; ++i) {
        const struct task *task = nurse_task(i);
        append(out, "%s{\"id\":\"N%02d\",\"kind\":\"nurse\",\"status\":\"%s\","
               "\"location\":\"%s\",\"checkpoint\":",
               i == 1 ? "" : ",", i, i > enabled_nurses ? "disabled" :
               task ? progresses[task->progress] : "available",
               locations[nurse_place[i] ? nurse_place[i] : STATION]);
        checkpoint_json(out, &nurse_checkpoint[i]);
        const struct control *c = &controls[i];
        append(out, ",\"mode\":\"%s\",\"controlled\":%s,\"control_version\":%d,\"display_id\":",
               modes[c->mode], c->mode ? "true" : "false", c->version);
        json_string(out, c->display);
        append(out, ",\"control_owner\":");
        json_string(out, c->owner);
        append(out, ",\"return_trolley\":%d,\"return_movement\":", nurse_return[i].trolley);
        movement_json(out, &nurse_return[i].motion);
        append(out, ",\"checkpoint_position\":");
        if (nurse_access[i].length) point_json(out, nurse_access[i].points[0]);
        else append(out, "null");
        append(out, "}");
    }
    for (int i = 1; i <= CLINIC_ROOMS; ++i) {
        int location = doctor_location(i);
        const struct doctor_work *job = &doctor_jobs[i];
        const struct patient *p = patient_by_id(clinic_occupant(location));
        bool busy = p || job->duty != DOCTOR_IDLE;
        const char *duty = job->duty != DOCTOR_IDLE ? doctor_duties[job->duty] : p ? statuses[p->status] : "idle";
        const struct movement *movement = job->duty != DOCTOR_IDLE ? &doctor_movement[i] :
            i > ROOMS ? &support_movement[i - ROOMS - 1] : &(struct movement){0};
        int origin = i <= ROOMS || p ? location : SUPPORT;
        if (movement->active)
            origin = care_time(movement->simulated) - movement->at >= walk_ms ? movement->to : movement->from;
        append(out, ",{\"id\":\"D%02d\",\"kind\":\"%s\",\"status\":\"%s\",\"movement\":", i,
               i <= ROOMS ? "doctor" : "specialist", !resource_enabled(location) ? "disabled" : busy ? "busy" : "available");
        movement_json(out, movement);
        append(out, ",\"duty\":\"%s\",\"location\":\"%s\",\"suspended_patient_id\":%d,\"review\":",
               duty, locations[origin], job->suspended_patient);
        const struct patient *reviewed = patient_by_id(job->patient);
        if (reviewed && reviewed->follow_up.doctor == i) {
            append(out, "{\"id\":%d,\"lease\":%d,\"patient_id\":%d,\"patient\":\"%c%02d\","
                   "\"location\":\"%s\",\"stage\":\"%s\",\"simulated\":%s,\"ready\":%s}",
                   reviewed->follow_up.sequence, job->lease, reviewed->id, case_prefix(reviewed), reviewed->number,
                   locations[job->bed], duty, job->simulated ? "true" : "false",
                   care_time(job->simulated) >= job->due ? "true" : "false");
        } else append(out, "null");
        append(out, "}");
    }
    append(out, "],\"events\":[");
    for (int i = 0; i < history_count && i < EVENTS; ++i) {
        const struct history *event = &history[(history_count - 1 - i) % EVENTS];
        append(out, "%s{\"id\":%d,\"time\":%" PRId64 ",\"kind\":\"%s\",\"message\":",
               i ? "," : "", history_count - i, event->time, event->kind);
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

static bool configure_care(char **args)
{
    int values[9];
    for (int i = 0; i < 9; ++i) {
        values[i] = positive(args[i + 1]);
        if (i < 7 ? values[i] < 1 || values[i] > 3600 :
            values[i] > 100 || (!values[i] && strcmp(args[i + 1], "0"))) return false;
    }
    if (values[1] > values[2] || values[3] > values[4] || values[5] > values[6]) return false;
    care_settings.round_interval = values[0];
    care_settings.round_min = values[1];
    care_settings.round_max = values[2];
    care_settings.observation_min = values[3];
    care_settings.observation_max = values[4];
    care_settings.postoperative_min = values[5];
    care_settings.postoperative_max = values[6];
    care_settings.abnormal_rate = values[7];
    care_settings.surgery_rate = values[8];
    record_event("care", "已套用留觀模擬參數");
    return true;
}

static void confirm_bed_emergency(struct patient *p, enum source source)
{
    struct task *task = new_task(CLINICAL_SUPPORT, p->location, p->id, source);
    if (task) {
        task->handoff = true;
        task->auto_managed = p->auto_managed;
    }
    triage(p, 1, true, true, false);
    if (task) p->waiting_support_requested = true;
}

static const char *care_demo(const char *event, int patient)
{
    if (!strcmp(event, "carts")) {
        if (!sim.configured) return "transition";
        int free_beds = 0, free_cases = 0;
        for (int i = 0; i < enabled_beds; ++i) if (!beds[i]) ++free_beds;
        for (int i = 0; i < PATIENTS; ++i) if (!patients[i].id) ++free_cases;
        if (free_beds < enabled_trolleys || free_cases < enabled_trolleys) return "resource_busy";
        for (int i = 0; i < enabled_trolleys; ++i) {
            struct patient *p = spawn_patient(false);
            if (!p) break;
            p->status = WAIT_BED;
            p->resource_wait_since = queue_clock;
            p->needs_er = false;
            p->needs_bed = true;
            p->level = 3;
            p->bed_order = ++next_bed_order;
            memset(&p->movement, 0, sizeof(p->movement));
            assign_doctor(p, enabled_rooms >= 2 ? 2 : 1, "consultation");
        }
        settle();
        return NULL;
    }
    if (!strcmp(event, "round")) {
        struct patient *p = patient_by_id(patient);
        if (!p || !observing(p) || active_aid(p->id)) return "observation_required";
        p->observation.next_round = care_time(p->observation.simulated);
        record_event("care", "%c%02d 已要求巡房", case_prefix(p), p->number);
        observation_tick();
        settle();
        return NULL;
    }
    if (!strcmp(event, "rounds")) {
        int count = 0;
        for (int i = 0; i < BEDS; ++i) {
            struct patient *p = patient_by_id(beds[i]);
            if (p && observing(p)) ++count;
        }
        if (count < 2) return "observation_required";
        for (int i = 0; i < BEDS; ++i) {
            struct patient *p = patient_by_id(beds[i]);
            if (p && observing(p)) p->observation.next_round = care_time(p->observation.simulated);
        }
        observation_tick();
        settle();
        return NULL;
    }
    struct patient *p = patient_by_id(patient);
    if (!p || !observing(p) || active_aid(p->id)) return "observation_required";
    if (!strcmp(event, "crisis") || !strcmp(event, "full_er")) {
        if (!strcmp(event, "full_er") && !er_full()) return "observation_required";
        confirm_bed_emergency(p, DASHBOARD);
    } else if (!strcmp(event, "review") || !strcmp(event, "postoperative") ||
               !strcmp(event, "busy_consultation") || !strcmp(event, "busy_surgery")) {
        if (!strcmp(event, "postoperative") && !p->observation.postoperative) return "observation_required";
        if (!strcmp(event, "busy_consultation") || !strcmp(event, "busy_surgery")) {
            const struct patient *other = p->primary_doctor ? patient_by_id(clinic_occupant(doctor_location(p->primary_doctor))) : NULL;
            if (!other || other->status != (!strcmp(event, "busy_surgery") ? OPERATING : CONSULTING))
                return "observation_required";
        }
        request_follow_up(p, p->auto_managed);
    } else return "invalid";
    settle();
    return NULL;
}

static const char *load_operations_demo(const char *event)
{
    if (!strcmp(event, "routine") || !strcmp(event, "scarce")) {
        if (!strcmp(event, "scarce")) {
            char *low[] = {"RESOURCES", "3", "2", "1", "1", "4", "1"};
            const char *error = configure_resources(low);
            if (error) return error;
            sim.interval = 2;
            sim.next_arrival = sim.clock + 2000;
        } else {
            char *full[] = {"RESOURCES", "9", "3", "2", "2", "10", "10"};
            const char *error = configure_resources(full);
            if (error) return error;
            int capacity = 0;
            for (int i = 0; i < PATIENTS; ++i)
                if (!patients[i].id || patients[i].simulated) ++capacity;
            if (capacity < 15) return "capacity";
            if (!presentation_reset_safe(0)) return "unsafe_reset";
            reset_simulation(sim.seed, 15, 8, sim.speed);
        }
    } else if (!strcmp(event, "critical") || !strcmp(event, "mass") ||
               !strcmp(event, "operation") || !strcmp(event, "protected")) {
        if (!strcmp(event, "protected")) {
            bool busy = false;
            for (int i = 0; i < TASKS; ++i) {
                const struct task *t = &tasks[i];
                if (t->id && (t->progress == PICKED_UP || (t->kind == CLINICAL_SUPPORT &&
                    t->progress == ARRIVED && !t->waiting_support))) busy = true;
            }
            if (!busy) return "protected_required";
        }
        int count = !strcmp(event, "mass") || !strcmp(event, "protected") ? 3 : 1;
        int capacity = 0;
        for (int i = 0; i < PATIENTS; ++i) {
            if (!patients[i].id) ++capacity;
        }
        if (capacity < count) return "capacity";
        for (int i = 0; i < count; ++i) {
            struct patient *p = spawn_patient(false);
            if (!p) break;
            p->level = 1;
            p->needs_er = true;
            p->demo_surgery = !strcmp(event, "operation");
            p->needs_bed = true;
        }
    } else if (!strcmp(event, "rescue_preempt")) {
        int candidates = 0;
        for (int i = 0; i < PATIENTS; ++i) {
            const struct patient *p = &patients[i];
            if (p->id && p->simulated && p->auto_managed && p->status == TRIAGE &&
                p->location == WAIT_A && !active_aid(p->id)) ++candidates;
        }
        while (candidates < enabled_nurses && spawn_patient(false)) ++candidates;
        stress_tasks(ESCORT, enabled_nurses, false);
        dispatch();
        for (int i = 0; i < TASKS; ++i) {
            struct task *t = &tasks[i];
            if (t->kind == ESCORT && t->source == SIMULATOR && t->progress == ASSIGNED) {
                accept_task(t, true);
                break;
            }
        }
        sim.force_phone_help = true;
        for (int i = 0; i < PATIENTS; ++i) {
            struct patient *p = &patients[i];
            if (phone_patient(p) && p->status != DISCHARGED) {
                p->force_er_on_help = true;
                sim.force_phone_help = false;
                break;
            }
        }
    } else return "invalid";
    record_event("scenario", "已建立緊急救援展示情境");
    return NULL;
}

static const char *simulation_command(char **args, int count)
{
    if (count < 2) return "invalid";
    const char *action = args[1];
    if (presentation.stage && (!strcmp(action, "reset") || !strcmp(action, "congestion") ||
        (!strcmp(action, "event") && count == 3 && !strcmp(args[2], "routine")))) return "presentation_active";
    if (!strcmp(action, "aging") && count == 3) {
        int interval = positive(args[2]);
        if (interval < 1 || interval > 3600) return "invalid";
        aging_interval = interval;
        record_event("simulation", "一般候診 Aging 間隔 %d 秒", interval);
        settle();
        return NULL;
    }
    bool resetting = !strcmp(action, "reset");
    bool starting = !strcmp(action, "start");
    if ((resetting || starting) && count == 6) {
        int seed = positive(args[2]), initial = positive(args[3]);
        int interval = positive(args[4]), speed = positive(args[5]);
        if (!seed || initial < 5 || initial > 30 || interval < 2 || interval > 30 ||
            speed < 1 || speed > 4) return "invalid";
        if (resetting || !sim.configured) {
            if (!presentation_reset_safe(0)) return "unsafe_reset";
            int available = 0;
            for (int i = 0; i < PATIENTS; ++i)
                if (!patients[i].id || patients[i].simulated) ++available;
            if (available < initial) return "capacity";
            reset_simulation(seed, initial, interval, speed);
        }
        if (resetting) return NULL;
    }
    if (!strcmp(action, "congestion") && count == 8 && !experiment_clock) {
        int seed = positive(args[2]), initial = positive(args[3]), interval = positive(args[4]);
        int low = positive(args[5]), burst = positive(args[6]), arrivals = positive(args[7]);
        if (!seed || initial < 5 || initial > 30 || interval < 2 || interval > 30 ||
            low < 1 || low > 300 || burst < 1 || burst > 120 || arrivals < 1 || arrivals > 30 ||
            burst * 4 < arrivals) return "invalid";
        int capacity = 0;
        for (int i = 0; i < PATIENTS; ++i)
            if (!patients[i].id || patients[i].simulated) ++capacity;
        if (capacity < initial) return "capacity";
        if (!presentation_reset_safe(0)) return "unsafe_reset";
        int speed = sim.configured ? sim.speed : 1;
        reset_simulation(seed, initial, interval, speed);
        sim.phase = 1;
        sim.low_seconds = low;
        sim.burst_seconds = burst;
        sim.burst_count = arrivals;
        sim.running = true;
        sim.last_tick = now;
        enroll_phones();
        record_event("scenario", "H・低負載開始");
        return NULL;
    }
    if (!sim.configured) return "transition";
    if (!strcmp(action, "arrivals") && count == 3 && (!experiment_clock || presentation.stage)) {
        if (strcmp(args[2], "0") && strcmp(args[2], "1")) return "invalid";
        bool drain = *args[2] == '0';
        if (sim.drain != drain) {
            sim.drain = drain;
            sim.next_arrival = sim.clock + sim.interval * INT64_C(1000);
            // During a live demo, an explicitly requested burst can run during Drain.
            if (drain && sim.phase == 2 && !sim.burst_scenario) sim.burst_attempted = sim.burst_count;
            record_event("simulation", "%s自動新增病患", drain ? "關閉" : "開啟");
        }
        return NULL;
    }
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
            reaper.held_key = 0;
            record_event("simulation", "已暫停自動模擬");
        }
    } else if (!strcmp(action, "configure") && count == 4) {
        int interval = positive(args[2]), speed = positive(args[3]);
        if (interval < 2 || interval > 30 || speed < 1 || speed > 4 || (presentation.formal && speed == 3))
            return "invalid";
        simulation_tick();
        if (interval != sim.interval) sim.next_arrival = sim.clock + interval * INT64_C(1000);
        sim.interval = interval;
        sim.speed = speed;
        record_event("simulation", "到院間隔 %d 秒｜模擬速度 %d 倍", interval, speed);
    } else if (!strcmp(action, "event") && count == 3) {
        const char *event = args[2];
        if (!strcmp(event, "ambulance")) {
            if (!arrive_ambulance()) return "capacity";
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
                if (observing(p) && p->observation.simulated && p->observation.due < sim.bed_pressure_until)
                    p->observation.due = sim.bed_pressure_until;
            }
            record_event("bed_pressure", "床位壓力情境｜延長模擬留觀");
        } else {
            const char *error = load_operations_demo(event);
            if (error) return error;
            if (sim.phase) {
                sim.phase = 0;
                sim.next_arrival = sim.clock + sim.interval * INT64_C(1000);
            }
        }
        settle();
    } else return "invalid";
    return NULL;
}

static int presentation_capacity(int exclude)
{
    int free_slots = 0, simulated = 0;
    for (int i = 0; i < PATIENTS; ++i) {
        if (!patients[i].id || (exclude && in_reset_scope(&patients[i], exclude))) ++free_slots;
        else simulated += patients[i].simulated;
    }
    int demo_slots = PATIENTS - RESERVED_PHONE_SLOTS - simulated;
    return free_slots < demo_slots ? free_slots : demo_slots;
}

static struct patient *presentation_arrival(int slot, int level, bool bed, bool ambulance, int delay)
{
    struct patient *p = add_arrival(ambulance, level, bed, delay, presentation.stage);
    if (p && slot >= 0) presentation.cases[presentation.stage - 1][slot] = p->id;
    return p;
}

static void presentation_leave_stage(void)
{
    if (presentation.stage == 9 && reaper.visible) hide_reaper();
}

static void select_presentation_stage(int stage)
{
    if (stage == presentation.stage) return;
    presentation_leave_stage();
    presentation.stage = stage;
    record_event("presentation", "已選擇展示情境 %d｜沿用目前系統狀態", stage);
}

static void start_live_simulation(int seed)
{
    if (sim.configured) return;
    // The LED now follows the simulation clock. Keep accumulated durations and restart the pending transition.
    congestion = (struct congestion){.level = congestion.level, .pending = congestion.level};
    congestion_last = 0;
    sim.configured = true;
    sim.initial = 5;
    sim.seed = seed;
    sim.rng = (uint32_t)seed;
    sim.interval = 10;
    sim.speed = 1;
    sim.next_arrival = 10000;
}

static const char *initialize_scenario(int stage, int seed, bool reset)
{
    if (!presentation_reset_safe(stage)) return "unsafe_reset";
    int count = 0, target = 0;
    switch (stage) {
    case 1: count = 6; break;
    case 2: case 3: count = enabled_rooms + 4; break;
    case 4: count = enabled_nurses; break;
    case 5: count = sim.configured ? 0 : 5; break;
    case 6: count = enabled_er + 1; break;
    case 7:
        for (int i = 0; i < enabled_beds; ++i) {
            const struct patient *p = patient_by_id(beds[i]);
            if (p && observing(p) && !in_reset_scope(p, stage)) { target = p->id; break; }
        }
        count = target ? 0 : 1;
        break;
    default: count = 5; break;
    }
    if (presentation_capacity(stage) < count) return "capacity";
    if (stage == 4) {
        int task_slots = 0;
        for (int i = 0; i < TASKS; ++i) {
            const struct task *t = &tasks[i];
            if (!t->id || t->progress == DONE || (t->kind == ESCORT &&
                in_reset_scope(patient_by_id(t->patient), stage))) ++task_slots;
        }
        if (task_slots < count) return "capacity";
    }

    start_live_simulation(seed);
    // Clear only this scenario's cases and use the current clock for new arrivals.
    // No simulated scheduler time elapses inside this command.
    clear_simulated_cases(stage, false);
    sim.running = false;
    if (stage == 8 && sim.burst_scenario == 8) sim.phase = sim.burst_scenario = 0;
    if (!reset) {
        sim.seed = seed;
        sim.rng = (uint32_t)seed;
    }
    memset(presentation.cases[stage - 1], 0, sizeof(presentation.cases[0]));
    presentation.tracked_task[stage - 1] = 0;
    if (target) presentation.cases[stage - 1][0] = target;
    const int levels[] = {5, 4, 2, 3};
    for (int i = 0; i < count; ++i) {
        int level = 3, delay = 0;
        bool bed = stage == 7 || stage == 6;
        if (stage == 1) level = 2 + i % 4;
        if (stage == 2 || stage == 3) {
            bed = i < enabled_rooms;
            if (!bed) {
                int offset = i - enabled_rooms;
                level = levels[offset];
                delay = walk_ms + offset * 2000;
            }
        }
        if (stage == 6) level = 1;
        struct patient *p = presentation_arrival(i, level, bed, stage == 6, delay);
        if (stage == 4) new_task(ESCORT, p->location, p->id, SIMULATOR);
        if (stage == 6 && i == 0) p->demo_surgery = true;
    }
    reaper.held_key = 0;
    last_key = (struct key_event){0};
    ++scene;
    presentation.prepared[stage - 1] = true;
    record_event("presentation", "情境 %d 已%s｜Seed %d", stage, reset ? "重設" : "初始化", sim.seed);
    settle();
    return NULL;
}

// Prepare advances simulated time through the production scheduler with random arrivals paused.
static void warm_step(void)
{
    sim.clock += 250;
    queue_clock += 250;
    advance_triage();
    scheduler_tick();
}

static bool demo_ready(void)
{
    return !demo_waiting();
}

static bool demo_observation_ready(void)
{
    return demo_observation_patient() != NULL;
}

static bool demo_background_consultation(void)
{
    const struct patient *p = patient_by_id(presentation.cases[6][demo_ward_count()]);
    return p && p->status == CONSULTING;
}

static bool demo_triage_started(void)
{
    const struct patient *p = patient_by_id(presentation.cases[presentation.stage - 1][0]);
    return p && p->status == TRIAGING;
}

static void demo_warm_until(bool (*ready)(void))
{
    int64_t deadline = sim.clock + 60000 + 12 * walk_ms;
    while (!ready() && sim.clock < deadline) warm_step();
}

static void prepare_final_demo(int stage, int seed)
{
    int speed = sim.configured && sim.speed != 3 ? sim.speed : 1;
    int interval = sim.configured ? sim.interval : 10;
    bool drain = sim.drain;
    system_reset(false);
    presentation.stage = stage;
    presentation.formal = true;
    start_live_simulation(seed);
    sim.running = sim.drain = true;
    int slot = 0;
    if (stage == 1) {
        presentation_arrival(slot++, 3, true, false, 0);
        demo_warm_until(demo_observation_ready);
    }
    if (stage <= 3) {
        for (int i = 0; i < enabled_rooms; ++i) {
            struct patient *p = presentation_arrival(slot++, 3, false, false, 0);
            p->treatment_ms = 60000 + 8 * walk_ms;
        }
        demo_warm_until(demo_clinics_busy);
        presentation_arrival(slot++, stage == 3 ? 2 : 5, false, false, 0);
        presentation_arrival(slot++, stage == 3 ? 5 : 2, false, false, 1000);
        if (stage == 3) presentation_arrival(slot++, 3, false, false, 2000);
        demo_warm_until(demo_ready);
        if (stage == 1) {
            presentation_arrival(slot++, 4, false, false, 0);
            presentation_arrival(slot++, 3, false, false, 0);
        }
    } else if (stage == 4) {
        // Fill clinics and build a real queue before the first ambulance handoff.
        for (int i = 0; i < enabled_rooms; ++i)
            presentation_arrival(slot++, 3, false, false, 0)->treatment_ms = 120000;
        demo_warm_until(demo_clinics_busy);
        struct patient *waiting = presentation_arrival(slot++, 4, false, false, 0);
        presentation.focus_patient = waiting->id;
        struct patient *first = presentation_arrival(slot++, 1, true, true, 0);
        first->treatment_ms = 45000;
        int64_t deadline = sim.clock + 60000 + 8 * walk_ms;
        while (first->status != MOVING_ER && sim.clock < deadline) warm_step();
        for (int i = 0; i < enabled_triage && i < enabled_nurses - 2; ++i)
            presentation_arrival(-1, 3, false, false, 0);
        while (first->status == MOVING_ER && sim.clock < deadline) warm_step();
        if (rooms[0] && free_nurse(0, NULL)) {
            new_task(AID, ROOM_1, rooms[0], SIMULATOR);
            settle();
        }
        for (int i = 0; i < enabled_nurses && free_nurse(0, NULL); ++i) {
            presentation_arrival(-1, 1, true, true, 0);
            settle();
        }
        if (rooms[1]) new_task(NURSING_HELP, ROOM_2, rooms[1], SIMULATOR);
        new_task(ESCORT, WAIT_A, waiting->id, SIMULATOR);
        for (int i = 0; i < enabled_triage; ++i) presentation_arrival(-1, 4, false, false, 0);
        settle();
        demo_warm_until(demo_ready);
    } else if (stage == 6) {
        for (int i = 0; i <= enabled_er; ++i) {
            struct patient *p = presentation_arrival(slot++, 1, true, false, 0);
            p->treatment_ms = 30000 + 6 * walk_ms;
            p->demo_surgery = i == 0;
        }
        presentation_arrival(slot, 3, false, false, 0);
        demo_warm_until(demo_ready);
        const struct waiting_queue queue = collect_waiting(ER_WAIT);
        if (queue.count) presentation.focus_patient = queue.entries[0].patient->id;
    } else if (stage == 7) {
        for (int i = 0; i < demo_ward_count(); ++i)
            presentation_arrival(slot++, 3, true, false, 0);
        demo_warm_until(demo_ward_admitted);
        presentation_arrival(slot++, 3, false, false, 0);
        demo_warm_until(demo_background_consultation);
        for (int i = 0; i < 2; ++i) presentation_arrival(slot++, 4 + i, false, false, 0);
        if (demo_ward_admitted()) {
            presentation.focus_patient = presentation.cases[6][demo_ward_count() - 1];
            for (int i = 0; i < demo_ward_count(); ++i) {
                struct patient *p = patient_by_id(presentation.cases[6][i]);
                p->observation.next_round = sim.clock + walk_ms + 2000 + i * DEMO_ROUND_SPACING_MS;
            }
            demo_warm_until(demo_ward_round_underway);
        }
    } else {
        for (int i = 0; i < 3; ++i) presentation_arrival(slot++, 3 + i % 3, false, false, 0);
        demo_warm_until(demo_triage_started);
    }
    sim.initial = sim.spawned;
    sim.running = false;
    sim.drain = drain;
    sim.speed = speed;
    sim.interval = interval;
    sim.next_arrival = sim.clock + interval * INT64_C(1000);
    presentation.prepared[stage - 1] = true;
    settle();
    update_congestion();
    const char *missing = demo_waiting();
    if (missing) record_event("presentation", "情境 %d 未就緒｜%s", stage, missing);
    else record_event("presentation", "情境 %d 準備完成｜Seed %d", stage, seed);
}

static const char *run_presentation(char *seed)
{
    if (presentation.formal && !presentation.started) {
        if (demo_waiting()) return "demo_not_ready";
        presentation.started = true;
    }
    start_live_simulation(positive(seed));
    char *start[] = {"SIM", "start", seed, "5", "10", "1"};
    return simulation_command(start, 6);
}

static const char *report_deterioration(struct patient *p, enum source source, enum condition outcome)
{
    if (!p || !observing(p)) return "observation_required";
    if (active_aid(p->id)) return "active_aid";
    struct task *task = new_task(AID, p->location, p->id, source);
    if (!task) return "capacity";
    task->auto_managed = p->auto_managed;
    task->demo_assessment = outcome;
    if (presentation.stage == 7) presentation.tracked_task[6] = task->id;
    care_record(p, "deterioration_reported", 0);
    if (p->primary_doctor) {
        care_record(p, "doctor_notified", p->primary_doctor);
        record_event("care", "D%02d 已收到 %c%02d 病況異常通知｜評估 #%d",
                     p->primary_doctor, case_prefix(p), p->number, task->id);
    }
    settle();
    return NULL;
}

static const char *presentation_incident(const char *event, int value)
{
    if (presentation.formal && !sim.running) return "transition";
    if (presentation.stage == 4 && !strcmp(event, "bell")) {
        if (!bell(DEMO_BUTTON)) return "capacity";
        settle();
        return NULL;
    }
    if (presentation.stage == 4 && !strcmp(event, "timeout")) {
        for (int i = 0; i < TASKS; ++i)
            if (tasks[i].id && tasks[i].delay_ack && tasks[i].progress < DONE) return "transition";
        for (int i = 0; i < PATIENTS; ++i) {
            struct patient *p = &patients[i];
            if (!p->id || p->demo_scenario != 4 || !p->auto_managed || p->status == DISCHARGED ||
                in_transport(p) || active_aid(p->id)) continue;
            struct task *task = new_task(AID, p->location, p->id, SIMULATOR);
            if (!task) return "capacity";
            task->delay_ack = true;
            presentation.tracked_task[3] = task->id;
            record_event("presentation", "已建立接單逾時展示任務 #%d", task->id);
            settle();
            return NULL;
        }
        return "presentation_cases";
    }
    if (presentation.stage == 5 && !strcmp(event, "ambulance")) {
        struct patient *p = arrive_ambulance();
        if (!p) return "capacity";
        presentation.cases[4][0] = p->id;
        settle();
        return NULL;
    }
    if (presentation.stage == 7) {
        if (!strcmp(event, "review") || !strcmp(event, "busy_consultation") || !strcmp(event, "round"))
            return care_demo(event, value);
        if (!strcmp(event, "crisis")) {
            int id = presentation.formal ? presentation.focus_patient : value;
            return report_deterioration(patient_by_id(id), DASHBOARD, CRITICAL);
        }
    }
    if (presentation.stage == 8 && !strcmp(event, "batch")) {
        if (presentation_capacity(0) < 5) return "capacity";
        for (int i = 0; i < 5; ++i) presentation_arrival(-1, 3 + i % 3, false, false, 0);
        record_event("presentation", "新增 5 位到院病患");
        return NULL;
    }
    if (presentation.stage == 8 && !strcmp(event, "burst")) {
        if (sim.phase == 2) return "transition";
        if (presentation_capacity(0) < 12) return "capacity";
        sim.phase = 2;
        sim.scenario_at = sim.clock;
        sim.burst_count = 12;
        sim.burst_scenario = 8;
        sim.burst_attempted = sim.burst_spawned = 0;
        sim.burst_seconds = 8;
        record_event("presentation", "已準備 8 秒內 12 位突發到院");
        return NULL;
    }
    return "transition";
}

static const char *presentation_command(char **args, int count)
{
    if (!controller_demo) return "controller_disabled";
    if (count != 8) return "invalid";
    if (strcmp(args[7], instance)) return "assignment";
    int expected_stage = positive(args[2]), expected_scene = positive(args[3]);
    if ((!expected_stage && strcmp(args[2], "0")) || (!expected_scene && strcmp(args[3], "0"))) return "invalid";
    if (expected_stage != presentation.stage || expected_scene != scene) return "assignment";
    const char *action = args[1];
    int value = positive(args[4]);
    int seed = positive(args[5]);
    if (!seed) return "invalid";
    if (!strcmp(action, "system_reset")) {
        if (strcmp(args[6], "confirm")) return "demo_confirm";
        system_reset(true);
        return NULL;
    }
    if (!strcmp(action, "prepare") || !strcmp(action, "replay")) {
        if (!strcmp(action, "replay")) value = presentation.stage;
        if (value < 1 || value > 9) return "invalid";
        if ((sim.running || phone_registrations) && strcmp(args[6], "confirm")) return "demo_confirm";
        prepare_final_demo(value, seed);
        return NULL;
    }
    if (!strcmp(action, "select")) {
        if (value < 1 || value > 9) return "invalid";
        select_presentation_stage(value);
        return NULL;
    }
    if (!strcmp(action, "reset_all")) {
        if (!presentation_reset_safe(0)) return "unsafe_reset";
        presentation_leave_stage();
        memset(&presentation, 0, sizeof(presentation));
        presentation.stage = 1;
        reset_simulation(seed, 0, 10, 1);
        sim.initial = 5;
        return NULL;
    }
    if (!presentation.stage) return "transition";
    if (!strcmp(action, "initialize") || !strcmp(action, "reset_scenario"))
        return initialize_scenario(presentation.stage, seed, !strcmp(action, "reset_scenario"));
    if (!strcmp(action, "exit")) {
        select_presentation_stage(0);
        presentation.formal = presentation.started = false;
        presentation.focus_patient = 0;
        return NULL;
    }
    if (!strcmp(action, "incident")) {
        if (!sim.configured) return "transition";
        return presentation_incident(args[6], value);
    }
    if (!strcmp(action, "continue") || !strcmp(action, "run")) {
        return run_presentation(args[5]);
    }
    if (!strcmp(action, "speed") || !strcmp(action, "interval")) {
        if (!sim.configured) return "transition";
        bool changing_speed = !strcmp(action, "speed");
        if (changing_speed ? (value != 1 && value != 2 && value != 4) : (value < 2 || value > 30)) return "invalid";
        char interval[12], speed[12];
        snprintf(interval, sizeof(interval), "%d", changing_speed ? sim.interval : value);
        snprintf(speed, sizeof(speed), "%d", changing_speed ? value : sim.speed);
        char *configure[] = {"SIM", "configure", interval, speed};
        return simulation_command(configure, 4);
    }
    if (!strcmp(action, "arrivals") && (value == 1 || !strcmp(args[4], "0"))) {
        char *arrivals[] = {"SIM", "arrivals", args[4]};
        return simulation_command(arrivals, 3);
    }
    if (!strcmp(action, "pause")) {
        char *pause[] = {"SIM", "pause"};
        return simulation_command(pause, 2);
    }
    return "invalid";
}

static const char *configure_resources(char **args)
{
    int nurses = positive(args[1]), doctors = positive(args[2]), er = positive(args[3]);
    int triage = positive(args[4]), beds_count = positive(args[5]), carts = positive(args[6]);
    if (nurses < 3 || nurses > NURSES || !doctors || doctors > ROOMS ||
        !er || er > ER_BEDS || !triage || triage > TRIAGE_STATIONS ||
        !beds_count || beds_count > BEDS || !carts || carts > TROLLEYS) return "invalid";
    for (int i = nurses + 1; i <= NURSES; ++i)
        if (nurse_task(i) || controls[i].mode != AUTO) return "resource_busy";
    for (int i = doctors; i < ROOMS; ++i)
        if (rooms[i] || doctor_jobs[i + 1].duty != DOCTOR_IDLE) return "resource_busy";
    for (int i = er; i < ER_BEDS; ++i)
        if (procedures[i] || doctor_jobs[ROOMS + i + 1].duty != DOCTOR_IDLE) return "resource_busy";
    for (int i = beds_count; i < BEDS; ++i)
        if (beds[i]) return "resource_busy";
    for (int i = triage; i < TRIAGE_STATIONS; ++i)
        if (triage_at(TR_1 + i) || triage_patient(TR_1 + i)) return "resource_busy";
    for (int i = carts; i < TROLLEYS; ++i)
        if (trolleys[i]) return "resource_busy";
    for (int i = 0; i < TASKS; ++i)
        if (tasks[i].id && tasks[i].kind == TRIAGE_WORK && tasks[i].nurse &&
            tasks[i].progress != DONE && tasks[i].location >= TR_1 + triage) return "resource_busy";
    enabled_nurses = nurses;
    enabled_rooms = doctors;
    enabled_er = er;
    enabled_triage = triage;
    enabled_beds = beds_count;
    enabled_trolleys = carts;
    record_event("resource", "資源設定已更新");
    settle();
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

static const char *task_action(char **args, bool er, const char *assessment, bool stretcher, struct output *out)
{
    struct task *task = task_by_id(positive(args[2]));
    int nurse = role(args[1], 'N', NURSES);
    if (!task) return "not_found";
    if (!nurse || controls[nurse].mode != AUTO || task->nurse != nurse ||
        task->lease != positive(args[3])) return "assignment";
    if (task->progress == PARKING_CART || task->progress == RESUMING || task->progress == SUSPENDED)
        return "transition";
    const char *action = args[4];
    if (task->handoff && task->progress == ARRIVED) return "transition";
    if (!strcmp(action, "takeover")) {
        if (!task->auto_managed || task->progress < ASSIGNED || task->progress == DONE) return "transition";
    } else if (!strcmp(action, "accept")) {
        if (task->kind == TRIAGE_WORK || task->progress < ASSIGNED) return "transition";
        if (task->progress == ASSIGNED) accept_task(task, false);
    } else if (!strcmp(action, "pickup") || !strcmp(action, "deliver")) {
        if (task->kind != TRANSPORT || task->return_only) return "transition";
        bool pickup = !strcmp(action, "pickup");
        enum progress required = pickup ? EN_ROUTE : PICKED_UP;
        if (task->progress < required) return "transition";
        if (task->progress == required) {
            struct patient *p = patient_by_id(task->patient);
            if (!p || !(pickup ? (task->reception ? p->status == TRIAGE : reserved_transport(p)) :
                        in_transport(p)) ||
                (pickup && !ready_for_pickup(task, p))) return "transition";
            if (!pickup && care_time(task->arrival_simulated) - task->arrival_at < walk_ms) return "transition";
            if (pickup) pickup_patient(task, p, false);
            else deliver_patient(task, p, false);
        }
    } else if (!strcmp(action, "arrive")) {
        if (task->kind == TRANSPORT || task->kind == TRIAGE_WORK) return "transition";
        if (task->progress < EN_ROUTE) return "transition";
        if (task->progress == EN_ROUTE) {
            if (!ready_for_nurse_arrival(task)) return "transition";
            arrive_task(task, false);
        }
    } else if (!strcmp(action, "link")) {
        if (task->kind != ON_SITE || task->progress != ARRIVED) return "transition";
        struct patient *p = patient_by_id(positive(args[5]));
        if (!p || p->location != task->location || p->status == DISCHARGED ||
            in_transport(p)) return "location";
        if (task->patient && task->patient != p->id) return "transition";
        if (!task->patient) {
            if (active_aid(p->id)) return "active_aid";
            task->patient = p->id;
            task->patient_number = p->number;
            task->simulated_patient = p->simulated;
            p->emergency_requested_at = task->created;
            struct rescue_report *report = find_report(task->rescue_id);
            if (report) {
                p->rescue_id = report->id;
                report->patient = p->id;
                report->number = p->number;
                report->level = p->level;
                report->simulated = p->simulated;
            }
            record("N%02d 確認現場求助病患為 %c%02d", nurse, case_prefix(p), p->number);
        }
    } else if (!strcmp(action, "complete")) {
        if ((task->kind == TRANSPORT && !task->reception) ||
            (task->kind == CLINICAL_SUPPORT && !task->waiting_support) || task->progress < ARRIVED ||
            (task->kind == ON_SITE && !task->patient))
            return "transition";
        int level = positive(args[5]);
        if ((strcmp(args[5], "0") && (level < 1 || level > 5)) ||
            (strcmp(args[6], "0") && strcmp(args[6], "1"))) return "invalid";
        if (task->progress == ARRIVED) {
            struct patient *p = patient_by_id(task->patient);
            bool bed = !strcmp(args[6], "1");
            if (task->reception) {
                if (!p || p->status != TRIAGING || !level ||
                    care_time(task->arrival_simulated) - task->arrival_at < 1600) return "transition";
                staff_takes_task(task);
                staff_takes_patient(p);
                finish_ambulance_triage(task, p, level, bed, er, false);
            } else if (task->kind == TRIAGE_WORK) {
                if (!p || p->status != TRIAGING || !level) return "transition";
                staff_takes_task(task);
                p->needs_stretcher = stretcher;
                finish_triage(task, p, level, bed, er, false);
            } else if (p && task->kind == WAITING_ROUND) {
                staff_takes_task(task);
                finish_waiting_round(task, p, !strcmp(assessment, "critical") || level == 1, false);
            } else if (p && observing(p) && (task->kind == ROUND || task->kind == NURSING_HELP || urgent(task->kind))) {
                int result = level == 1 || (level == 2 && er) ? CRITICAL : STABLE;
                if (strcmp(assessment, "none")) {
                    for (result = STABLE; result <= CRITICAL && strcmp(assessment, conditions[result]); ++result) {}
                    if (result > CRITICAL) return "invalid";
                }
                if (task->kind == ROUND && care_time(task->arrival_simulated) - task->arrival_at < task->round_remaining)
                    return "transition";
                staff_takes_task(task);
                finish_observation_check(task, p, result, false);
            } else {
                staff_takes_task(task);
                if (p && level && p->status != DISCHARGED && urgent(task->kind)) triage(p, level, bed, er, false);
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

static const char *review_action(char **args, struct output *out)
{
    int doctor = role(args[1], 'D', CLINIC_ROOMS);
    struct patient *p = patient_by_id(positive(args[2]));
    if (!doctor || !p || p->follow_up.doctor != doctor || strcmp(args[7], instance)) return "assignment";
    struct doctor_work *job = &doctor_jobs[doctor];
    if (job->patient != p->id || job->lease != positive(args[3]) ||
        p->follow_up.sequence != positive(args[4])) return "assignment";
    if (!observing(p) || active_aid(p->id) || active_transfer(p->id)) return "transition";
    const char *action = args[5], *outcome = args[6];
    if (!strcmp(action, "accept") && job->duty == REVIEW_ASSIGNED) {
        if (!job->simulated && now >= job->due) return "assignment";
        doctor_use_wall_clock(doctor);
        doctor_go(doctor);
    } else if (!strcmp(action, "takeover") && job->simulated) {
        doctor_use_wall_clock(doctor);
        if (job->duty == REVIEW_ASSIGNED) job->due = now + ack_timeout * INT64_C(1000);
    } else if (!strcmp(action, "arrive") && job->duty == REVIEW_MOVING && care_time(job->simulated) >= job->due) {
        doctor_use_wall_clock(doctor);
        doctor_arrive(doctor, p);
    } else if (!strcmp(action, "start") && job->duty == REVIEW_ARRIVED) {
        doctor_use_wall_clock(doctor);
        doctor_start_review(doctor, p);
    } else if (!strcmp(action, "finish") && job->duty == REVIEW_ACTIVE) {
        if (strcmp(outcome, "continue") && strcmp(outcome, "adjust") &&
            strcmp(outcome, "rescue") && strcmp(outcome, "discharge")) return "invalid";
        if (!strcmp(outcome, "discharge") && doctor != p->primary_doctor) return "assignment";
        if (!strcmp(outcome, "discharge")) {
            const struct task *round = active_patient_task(p->id, ROUND);
            if (active_patient_task(p->id, NURSING_HELP) ||
                (round && round->progress > ASSIGNED && round->progress != SUSPENDED)) return "transition";
            staff_takes_patient(p);
        }
        doctor_use_wall_clock(doctor);
        finish_review(doctor, p, outcome);
    } else return "transition";
    settle();
    patient_json(out, p);
    return NULL;
}

/* Normalized patient anchors and corridor waypoints shared with web/floor.js. */
struct map_room { struct point point, door, turn; };
static const struct map_room map_rooms[] = {
    [WAIT_A] = {{12,30},{12,42}}, [ROOM_1] = {{32,34},{32,42}},
    [ROOM_2] = {{50,34},{50,42}}, [ROOM_3] = {{68,34},{68,42}},
    [RESUS] = {{88,34},{88,42}}, [SURGERY] = {{88,90},{79,89},{78.5,89}},
    [STATION] = {{46,76},{46,56}}, [ENTRY] = {{6,84},{13,56},{13,72}},
    [TRIAGE_DESK] = {{30,74},{30,56}}, [AMBULANCE_BAY] = {{96,49},{96,49}},
    [EXIT] = {{6,94},{13,56},{13,72}}, [SUPPORT] = {{30,90},{30,56},{30,83}},
    [PARKING] = {{46,92},{46,56},{46,84}},
    [ER_1] = {{83.5,30},{88,42},{88,34}}, [ER_2] = {{92.5,30},{88,42},{88,34}},
    [OR_1] = {{88,90},{79,89},{78.5,89}},
    [TR_1] = {{26.2,76},{30,56},{30,66}}, [TR_2] = {{34,76},{30,56},{30,66}},
    [CP_1] = {{22,52.5},{22,49}}, [CP_1 + 1] = {{58,52.5},{58,49}}, [CP_1 + 2] = {{73,52.5},{73,49}}
};

static struct map_room patient_room(const struct patient *p, int place)
{
    int index = p->number - 1;
    if (bay_location(place)) {
        int bay = place - WB_1;
        double y = bay < 5 ? 66.5 : 76.5;
        return (struct map_room){{81.2 + bay % 5 * 3.6,y},{88,56},{88,y}};
    }
    struct map_room room = map_rooms[place];
    if (place >= BED_1 && place < ENTRY) {
        int bed = place - BED_1;
        double y = bed < 5 ? 72 : 89;
        return (struct map_room){{58 + bed % 5 * 4.1,y},{66,56},{66,y}};
    }
    if (place == WAIT_A) {
        int seat = p->seat > 0 ? p->seat - 1 : (p->id - 1) % WAITING_SEATS;
        if (seat >= WAITING_SEATS) {
            int overflow = seat - WAITING_SEATS;
            room.point = (struct point){4.5 + overflow % 5 * 3.9, 60.5 + overflow / 5 % 3 * 4.5 + overflow / 15 * .45};
            room.door = (struct point){13,56};
            room.turn = (struct point){13,60};
        } else room.point = (struct point){4.5 + seat % 5 * 3.9, 23 + seat / 5 * 5.1};
    } else if (place == TRIAGE_DESK) {
        room.point = (struct point){25 + index % 5 * 2.4, 67 + index / 5 % 3 * 5};
    } else if (place == ENTRY) {
        room.point = (struct point){5 + index % 4 * 2, 80 + index / 4 % 2 * 7};
    } else if (place == TR_1 || place == TR_2) {
        room.point.x += 1.6;
    } else if ((place >= ROOM_1 && place <= RESUS) || specialist_location(place)) {
        room.point.x += 1.4;
    }
    return room;
}

static double point_distance(struct point a, struct point b)
{
    return hypot((a.x - b.x) * 1.6, a.y - b.y);
}

static struct point between(struct point a, struct point b, double progress)
{
    double t = fmin(1, fmax(0, progress));
    return (struct point){a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
}

static int outward_points(struct point *path, struct map_room room, bool door, bool side)
{
    int n = 0;
    if (!door) path[n++] = room.point;
    if (!door && room.turn.x && !side) path[n++] = room.turn;
    path[n++] = room.door;
    if (side) path[n++] = room.turn;
    path[n++] = (struct point){side ? room.turn.x : room.door.x, 49};
    return n;
}

static int patient_path(struct point *path, const struct patient *p, const struct movement *m, bool loaded)
{
    struct map_room from = patient_room(p, m->from), to = patient_room(p, m->to);
    if (m->from == m->to && m->from_door == m->to_door && !loaded) {
        path[0] = m->from_door ? from.door : from.point;
        return 1;
    }
    int n = outward_points(path, from, m->from_door, m->from == OR_1 || m->from == SURGERY);
    if (loaded && p->stopped_path.length) {
        n = p->stopped_path.length;
        memcpy(path, p->stopped_path.points, (size_t)n * sizeof(*path));
    }
    struct point end[5];
    if (m->from == m->to && !loaded) {
        n = outward_points(end, from, false, m->from == OR_1 || m->from == SURGERY) - 1;
        for (int i = 0; i < n; ++i) path[i] = end[m->from_door ? n - i - 1 : i];
        return n;
    }
    int length = outward_points(end, to, m->to_door, m->to == OR_1 || m->to == SURGERY);
    for (int i = length - 1; i >= 0; --i) path[n++] = end[i];
    if (loaded) {
        path[n - 1] = patient_room(p, m->to).point;
        if ((m->to >= ROOM_1 && m->to <= RESUS) || specialist_location(m->to)) path[n - 1].x -= 1.4;
        if (!bay_location(m->to)) path[n - 1].y -= 4;
        if (p->trolley && m->from >= ROOM_1 && m->from <= ROOM_3) {
            path[0].x -= 1.4;
            path[0].y -= 4;
        }
    }
    return n;
}

static struct point path_position(const struct point *path, int n, double progress, int *next)
{
    double length = 0;
    for (int i = 1; i < n; ++i) length += point_distance(path[i - 1], path[i]);
    double left = fmin(1, fmax(0, progress)) * length;
    for (int i = 1; i < n; ++i) {
        double segment = point_distance(path[i - 1], path[i]);
        if (segment > 0 && left <= segment) {
            *next = i;
            return between(path[i - 1], path[i], left / segment);
        }
        left -= segment;
    }
    *next = n;
    return path[n - 1];
}

static int walking_path(const struct patient *p, struct point *path)
{
    int n = 0;
    for (int i = 0; i < p->previous_count; ++i) {
        const struct approach *step = &p->previous[i];
        n += patient_path(path + n, p, &step->movement, false);
        int next;
        struct point at = path_position(path, n, (double)step->elapsed / walk_ms, &next);
        memmove(path + 1, path + next, (size_t)(n - next) * sizeof(*path));
        path[0] = at;
        n = 1 + n - next;
    }
    return n + patient_path(path + n, p, &p->movement, false);
}

static struct point patient_point(const struct patient *p)
{
    const struct task *transport = in_transport(p) ? active_transfer(p->id) : NULL;
    struct point path[36];
    int next;
    if (transport && transport->progress == PICKED_UP) {
        struct movement m = {.from = transport->location, .to = transport->bed};
        int n = patient_path(path, p, &m, true);
        double elapsed = care_time(transport->arrival_simulated) - transport->arrival_at;
        return path_position(path, n, elapsed / walk_ms, &next);
    }
    if (p->stopped_path.length) return p->stopped_path.points[0];
    if (!p->movement.active) {
        struct point point = patient_room(p, p->location).point;
        if (p->trolley && p->location >= ROOM_1 && p->location <= ROOM_3) {
            point.x -= 1.4;
            point.y -= 4;
        }
        return point;
    }
    int n = walking_path(p, path);
    return path_position(path, n, (double)(care_time(p->movement.simulated) - p->movement.at) / walk_ms, &next);
}

/* The emergency ETA, interruption position and browser share this normalized map. */
static struct map_room nurse_room(int place, int nurse, int trolley)
{
    const struct patient marker = {.number = 1};
    struct map_room room = bay_location(place) || (place >= BED_1 && place < ENTRY) ?
        patient_room(&marker, place) : map_rooms[place];
    static const struct point homes[] = {
        {41,75},{46,75},{51,75},{43,80},{49,80},{40,67},{52,67},{42,71},{50,71}
    };
    if (place == STATION) room.point = homes[nurse - 1];
    else if (place == PARKING) {
        int slot = trolley > 0 ? trolley - 1 : 0;
        room.point = (struct point){39.8 + slot % 5 * 3, slot < 5 ? 88.5 : 95};
    } else if (place == WAIT_A) room.point.y = 34;
    else if (place == TR_1 || place == TR_2) room.point.x -= 1.2;
    else if (bay_location(place)) room.point.y -= 3;
    else if (place >= BED_1 && place < ENTRY) {
        room.point.x += 1.4;
        room.point.y += 2;
    } else if ((place >= ROOM_1 && place <= RESUS) || specialist_location(place)) room.point.x -= 2.2;
    return room;
}

static struct map_room trolley_bedside(int place)
{
    const struct patient marker = {.number = 1};
    struct map_room room = bay_location(place) || (place >= BED_1 && place < ENTRY) ?
        patient_room(&marker, place) : map_rooms[place];
    if (!bay_location(place) && place != AMBULANCE_BAY && place < CP_1) room.point.y -= 4;
    return room;
}

static struct point trolley_point(int location)
{
    return trolley_bedside(location).point;
}

static void append_point(struct route *route, struct point point)
{
    if (route->length && point_distance(route->points[route->length - 1], point) < .001) return;
    if (route->length < (int)(sizeof(route->points) / sizeof(*route->points)))
        route->points[route->length++] = point;
}

static bool side_room(int location)
{
    return location == OR_1 || location == SURGERY;
}

static struct route join_rooms(int from, struct map_room source, int to, struct map_room destination, bool door)
{
    struct route route = {0};
    if (from == to) {
        append_point(&route, source.point);
        if (point_distance(source.point, door ? destination.door : destination.point) > .001) {
            if (destination.turn.x) append_point(&route, destination.turn);
            append_point(&route, door ? destination.door : destination.point);
        }
        return route;
    }
    if (from == STATION && to == PARKING) {
        append_point(&route, source.point);
        append_point(&route, destination.turn);
        append_point(&route, destination.point);
        return route;
    }
    route.length = outward_points(route.points, source, false, side_room(from));
    struct point end[5];
    int count = outward_points(end, destination, door, side_room(to));
    while (count) append_point(&route, end[--count]);
    return route;
}

static double route_distance(const struct route *route)
{
    double total = 0;
    for (int i = 1; i < route->length; ++i) total += point_distance(route->points[i - 1], route->points[i]);
    return total;
}

static struct route path_to_hall(const struct point *points, int length, double progress)
{
    int next;
    struct point at = path_position(points, length, progress, &next);
    if (fabs(at.y - 49) < .001) return (struct route){.points = {at}, .length = 1};
    struct route ahead = {.points = {at}, .length = 1}, back = ahead;
    for (int i = next; i < length; ++i) {
        append_point(&ahead, points[i]);
        if (points[i].y == 49) break;
    }
    for (int i = next - 1; i >= 0; --i) {
        append_point(&back, points[i]);
        if (points[i].y == 49) break;
    }
    bool ahead_hall = ahead.points[ahead.length - 1].y == 49;
    bool back_hall = back.points[back.length - 1].y == 49;
    if (ahead_hall && (!back_hall || route_distance(&ahead) < route_distance(&back))) return ahead;
    return back;
}

static struct route route_to_hall(struct route route, double progress)
{
    return path_to_hall(route.points, route.length, progress);
}

static void stop_patient_walk(struct patient *p)
{
    const struct movement *motion = &p->movement;
    if (!motion->active) return;
    int64_t elapsed = care_time(motion->simulated) - motion->at;
    if (elapsed < walk_ms || motion->to != p->location || motion->to_door) {
        struct point path[36];
        int length = walking_path(p, path);
        p->stopped_path = path_to_hall(path, length, (double)elapsed / walk_ms);
        struct point end = p->stopped_path.points[p->stopped_path.length - 1];
        append_point(&p->stopped_path, (struct point){end.x, 49});
    }
    p->movement = (struct movement){0};
    p->previous_count = 0;
}

static struct route approach_stopped_patient(struct route route, const struct patient *p)
{
    for (int i = route.length - 1; i >= 0; --i) {
        if (route.points[i].y == 49) {
            route.length = i + 1;
            break;
        }
    }
    for (int i = p->stopped_path.length - 1; i >= 0; --i)
        append_point(&route, p->stopped_path.points[i]);
    return route;
}

static struct route cart_motion(const struct task *task)
{
    int nurse = task->nurse;
    struct map_room rack = nurse_room(PARKING, nurse, task->trolley);
    if (task->progress == RETURNING)
        return join_rooms(task->bed, trolley_bedside(task->bed), PARKING, rack, false);
    if (task->cart_origin) rack = nurse_room(task->cart_origin, nurse, task->trolley);
    const struct patient *p = patient_by_id(task->patient);
    struct map_room target = p ? patient_room(p, task->location) : trolley_bedside(task->location);
    struct route route = join_rooms(task->cart_origin ? task->cart_origin : PARKING, rack, task->location, target, false);
    return p && p->stopped_path.length ? approach_stopped_patient(route, p) : route;
}

static struct route diverted_access(const struct task *task)
{
    int64_t elapsed = travel_elapsed(task);
    struct route route = task->approach;
    int duration = task->approach_ms;
    if (task->progress == RETURNING) {
        route = cart_motion(task);
        elapsed = care_time(task->return_simulated) - task->return_at;
        duration = walk_ms;
    } else if (pushing_empty_cart(task)) {
        route = cart_motion(task);
        elapsed = care_time(task->route_simulated) - task->fetch_at;
        duration = task->empty_leg_ms;
    }
    if (!route.length) return route;
    struct route access = route_to_hall(route, (double)elapsed / (duration ? duration : walk_ms));
    if (access.points[access.length - 1].y != 49) {
        /* Paths within one room and the direct station-to-rack path lack a hall waypoint. */
        struct map_room origin = nurse_room(task->origin, task->nurse, task->origin_trolley);
        struct point exit_path[5];
        int count = outward_points(exit_path, origin, false, side_room(task->origin));
        for (int i = 1; i < count; ++i) append_point(&access, exit_path[i]);
    }
    return access;
}

static struct route from_access(struct route access, int to, struct map_room destination, bool door)
{
    struct point end[5];
    int count = outward_points(end, destination, door, side_room(to));
    while (count) append_point(&access, end[--count]);
    return access;
}

static struct route nurse_approach(int nurse, int location, bool door, int trolley)
{
    const struct movement *returning = &nurse_return[nurse].motion;
    struct map_room target = nurse_room(location, nurse, trolley);
    if (nurse_access[nurse].length) return from_access(nurse_access[nurse], location, target, door);
    if (returning->active && care_time(returning->simulated) - returning->at < walk_ms) {
        struct route route = join_rooms(returning->from, nurse_room(returning->from, nurse, nurse_return[nurse].trolley),
            STATION, nurse_room(STATION, nurse, trolley), false);
        double elapsed = care_time(returning->simulated) - returning->at;
        return from_access(route_to_hall(route, elapsed / walk_ms), location, target, door);
    }
    int from = nurse_place[nurse] ? nurse_place[nurse] : STATION;
    return join_rooms(from, nurse_room(from, nurse, trolley), location, target, door);
}

static struct route parking_route(const struct task *task, int location, struct route access)
{
    return from_access(access, location, nurse_room(location, task->nurse, task->trolley), false);
}

static int choose_park(const struct task *task, struct route access, struct route *trip)
{
    int best = PARKING;
    double shortest = HUGE_VAL;
    for (int bay = CP_1; bay < CP_1 + CORRIDOR_BAYS; ++bay) {
        bool occupied = false;
        for (int i = 0; i < enabled_trolleys; ++i)
            if (i != task->trolley - 1 && corridor_carts[i].bay == bay) occupied = true;
        if (occupied) continue;
        struct route path = parking_route(task, bay, access);
        double distance = route_distance(&path);
        if (distance < shortest) {
            shortest = distance;
            best = bay;
            *trip = path;
        }
    }
    if (best == PARKING) *trip = parking_route(task, best, access);
    return best;
}

static int route_eta(const struct route *route)
{
    int eta = (int)ceil(route_distance(route) * walk_ms / 62.0);
    return eta < 250 ? 250 : eta;
}

static int rescue_eta(int nurse, const struct task *replaced, const struct task *next)
{
    const struct patient *p = patient_by_id(next->patient);
    int goal = next->location, trolley = 0;
    if (next->kind == TRANSPORT && !(p && p->trolley)) {
        trolley = trolley_for_task(next, p);
        goal = trolley && corridor_carts[trolley - 1].bay ? corridor_carts[trolley - 1].bay : PARKING;
    }
    bool door = urgent(next->kind);
    if (!replaced || replaced->progress == ASSIGNED) {
        struct route route = nurse_approach(nurse, goal, door, trolley);
        return route_eta(&route);
    }
    if (replaced->progress == ARRIVED) {
        struct route route = join_rooms(replaced->location, nurse_room(replaced->location, nurse, 0),
            goal, nurse_room(goal, nurse, trolley), door);
        return route_eta(&route);
    }
    struct route access = diverted_access(replaced);
    int park_ms = 0;
    if (pushing_empty_cart(replaced)) {
        struct route park;
        int bay = choose_park(replaced, access, &park);
        park_ms = (int)ceil(route_distance(&park) * walk_ms / 100.0);
        struct route route = join_rooms(bay, nurse_room(bay, nurse, replaced->trolley),
            goal, nurse_room(goal, nurse, trolley), door);
        return park_ms + route_eta(&route);
    }
    struct route route = from_access(access, goal, nurse_room(goal, nurse, trolley), door);
    return route_eta(&route);
}

static void park_for_interruption(struct task *task)
{
    struct route access = diverted_access(task);
    task->park_destination = choose_park(task, access, &task->parking_path);
    task->parking_ms = (int)ceil(route_distance(&task->parking_path) * walk_ms / 100.0);
    if (task->parking_ms < 250) task->parking_ms = 250;
    if (task->progress == RETURNING) {
        // The patient has been handed off; the interrupted work only moves the empty cart.
        task->patient = task->patient_number = task->rescue_id = 0;
        task->return_only = true;
    }
    int i = task->trolley - 1;
    corridor_carts[i].bay = task->park_destination == PARKING ? 0 : task->park_destination;
    corridor_carts[i].original_task = task->id;
    task->progress = PARKING_CART;
    task->parking_simulated = task->auto_managed && sim.running;
    task->safe_at = care_time(task->parking_simulated);
    task->lease = ++next_lease;
    record_event("preempt", "N%02d 安全停放空推床 T%02d → %s｜任務 #%d",
                 task->nurse, task->trolley, locations[task->park_destination], task->id);
}

static bool reaper_target(const struct patient *p)
{
    return p && p->id && (!p->ambulance || p->ambulance_triaged) && p->level != 1 && !p->needs_er && p->status != DISCHARGED &&
           !specialist_location(p->location) && p->status != WAIT_OR && p->status != OR_RESERVED &&
           p->status != MOVING_OR && p->status != WAIT_ER && p->status != ER_RESERVED &&
           p->status != MOVING_ER && !active_aid(p->id) && !handoff_task(p->id);
}

static struct point reaper_position(void)
{
    return reaper.move_ms ? between(reaper.from, reaper.to, (double)(sim.clock - reaper.move_at) / reaper.move_ms) :
                            reaper.to;
}

static void move_reaper(struct point to, int64_t duration)
{
    reaper.from = reaper_position();
    reaper.to = (struct point){fmin(97, fmax(3, to.x)), fmin(96, fmax(6, to.y))};
    reaper.move_at = sim.clock;
    reaper.move_ms = duration;
    if (fabs(reaper.to.x - reaper.from.x) > .1) reaper.facing_left = reaper.to.x < reaper.from.x;
}

static void reset_controller(void)
{
    memset(&reaper, 0, sizeof(reaper));
    reaper.to = reaper.from = (struct point){48,49};
    reaper.result = reaper.attack_result = "ready";
    memset(reaper_log, 0, sizeof(reaper_log));
    reaper_log_count = 0;
    last_key = (struct key_event){0};
}

static void controller_result(const char *result, const char *message)
{
    reaper.result = result;
    record_event("controller", "%s", message);
}

static struct task *request_demo_aid(struct patient *p, enum source source, enum condition assessment)
{
    struct task *task = new_task(AID, p->location, p->id, source);
    if (!task) return NULL;
    task->auto_managed = p->auto_managed;
    task->demo_assessment = assessment;
    if (in_transport(p))
        record_event("rescue", "%c%02d 轉送中保留緊急評估 #%d｜等待安全交接",
                     case_prefix(p), p->number, task->id);
    if (assessment != STABLE && source != REAPER)
        record_event("care", "%c%02d 已建立護理評估任務 #%d", case_prefix(p), p->number, task->id);
    return task;
}

static struct patient *choose_target(int previous, bool observation, bool random)
{
    struct patient *next = NULL, *first = NULL;
    unsigned count = 0;
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        if (!reaper_target(p) || (observation && !observing(p))) continue;
        if (random) {
            if (random_next() % ++count == 0) next = p;
        } else {
            if (!first || p->id < first->id) first = p;
            if (p->id > previous && (!next || p->id < next->id)) next = p;
        }
    }
    return next ? next : first;
}

static struct patient *nearest_target(void)
{
    struct point at = reaper_position();
    struct patient *nearest = NULL;
    double reach = 13;
    for (int i = 0; i < PATIENTS; ++i) {
        struct patient *p = &patients[i];
        if (!reaper_target(p)) continue;
        double distance = point_distance(at, patient_point(p));
        if (distance <= reach) {
            nearest = p;
            reach = distance;
        }
    }
    return nearest;
}

static void attack_result(const char *result, const char *message)
{
    reaper.attack_result = reaper.result = result;
    record_reaper(result, reaper.attack_target, NULL, "%s", message);
}

static void swing_reaper(void)
{
    if (!reaper.visible || !sim.running) {
        attack_result("paused_or_hidden", "揮刀失敗｜請先召喚死神並開始模擬");
        return;
    }
    if (sim.clock < reaper.cooldown_until ||
        (reaper.attack_event_id && sim.clock - reaper.swing_at < reaper.swing_ms)) {
        attack_result("cooldown", "揮刀失敗｜冷卻中");
        return;
    }
    struct patient *p = reaper.selected ? patient_by_id(reaper.selected) : nearest_target();
    if (!reaper_target(p)) {
        attack_result("no_target", "揮刀失敗｜沒有範圍內的有效病患");
        return;
    }
    struct point at = reaper_position(), target = patient_point(p);
    if (point_distance(at, target) > 13) {
        attack_result("out_of_range", "揮刀失敗｜目標超出攻擊範圍");
        return;
    }
    move_reaper(at, 0);
    reaper.facing_left = target.x < at.x;
    reaper.swinging = true;
    reaper.swing_at = sim.clock;
    reaper.swing_ms = attack_duration_ms * sim.speed;
    reaper.cooldown_until = sim.clock + attack_cooldown_ms;
    reaper.attack_target = p->id;
    reaper.attack_event_id = last_key.event_id;
    ++reaper.attacks;
    attack_result("swinging", "死神揮動鐮刀");
}

static void controller_tick(void)
{
    if (!controller_demo || !reaper.visible) return;
    struct patient *target = patient_by_id(reaper.selected);
    if (reaper.selected && !reaper_target(target)) {
        reaper.selected = 0;
        if (reaper.mode == REAPER_TRACKING) reaper.mode = REAPER_MANUAL;
        move_reaper(reaper_position(), 0);
    }
    if (!sim.running) return;
    if (reaper.swinging && sim.clock - reaper.swing_at >= reaper.swing_ms * 3 / 5) {
        reaper.swinging = false;
        struct patient *p = patient_by_id(reaper.attack_target);
        if (!reaper_target(p) || point_distance(reaper_position(), patient_point(p)) > 13) {
            attack_result("miss", "揮刀落空｜目標移動或已不符合條件");
        } else {
            ++reaper.hits;
            struct task *assessment = request_demo_aid(p, REAPER, CRITICAL);
            if (!assessment) {
                attack_result("capacity", "命中｜目前無法新增緊急任務");
            } else {
                buzzer_submit(BUZZER_ASSESSMENT, assessment->id, audio_group(p));
                ++reaper.deteriorations;
                ++reaper.waiting;
                reaper.hit_patient = p->id;
                reaper.hit_until = sim.clock + 2200;
                reaper.result = reaper.attack_result = "hit";
                record_reaper("hit", p->id, assessment, "命中 %c%02d｜緊急評估任務 #%d",
                              case_prefix(p), p->number, assessment->id);
                settle();
            }
        }
    }
    if (reaper.attack_event_id && sim.clock - reaper.swing_at < reaper.swing_ms) return;
    if (reaper.mode == REAPER_TRACKING && reaper.selected && sim.clock - reaper.move_at >= reaper.move_ms) {
        struct point at = reaper_position(), p = patient_point(target);
        double distance = point_distance(at, p);
        if (distance > 7.5) move_reaper(between(at, p, fmin(9 + sim.speed * 2, distance - 7) / distance), 280 * sim.speed);
    } else if (reaper.mode == REAPER_PATROL && sim.clock - reaper.move_at >= reaper.move_ms) {
        const struct point patrol[] = {{15,44},{27,76},{66,60},{85,76},{88,43},{48,21}};
        move_reaper(patrol[reaper.patrol_step++ % (sizeof(patrol) / sizeof(*patrol))], 3300);
    }
}

static void keypad_special(char key)
{
    int slot = key - 'B';
    if (!sim.configured || !sim.running) {
        controller_result("start_required", "請先開始模擬再觸發展示事件");
        return;
    }
    if (sim.clock < reaper.event_until[slot]) {
        controller_result("event_cooldown", "展示事件冷卻中");
        return;
    }
    reaper.event_until[slot] = sim.clock + 2400;
    if (key == 'B') {
        if (!arrive_ambulance()) {
            controller_result("capacity", "無法新增救護車病患｜場景容量已滿");
            return;
        }
        controller_result("ambulance", "救護車抵達｜等候推床接駁與入口檢傷");
    } else if (key == 'C') {
        int accepted = 0;
        for (int i = 0; i < 3; ++i) {
            struct patient *p = choose_target(0, false, true);
            if (!p || !request_demo_aid(p, CONTROLLER, STABLE)) break;
            ++accepted;
        }
        if (accepted) {
            reaper.result = "surge";
            record_event("surge", "控制器觸發同時緊急求助｜%d 位病患", accepted);
        } else controller_result("no_target", "沒有可觸發緊急求助的病患");
    } else {
        bool demo_ward = presentation.formal && presentation.stage == 7;
        struct patient *p = demo_ward ? patient_by_id(presentation.focus_patient) : choose_target(0, true, true);
        const char *error = report_deterioration(p, CONTROLLER, demo_ward ? CRITICAL : REVIEW);
        if (!error) {
            reaper.result = "observation";
        } else controller_result(!strcmp(error, "observation_required") ? "no_observation" : error,
                                 "沒有可安排的留觀惡化任務");
    }
    settle();
}

static void hide_reaper(void)
{
    move_reaper(reaper_position(), 0);
    if (reaper.swinging) reaper.attack_result = "cancelled";
    reaper.visible = reaper.swinging = false;
    reaper.attack_event_id = reaper.attack_target = 0;
    reaper.selected = reaper.held_key = 0;
    reaper.mode = REAPER_MANUAL;
    reaper.result = "hidden";
    record_reaper("hidden", 0, NULL, "死神已隱藏");
}

static const char *handle_key(struct key_event event, const char *owner)
{
    if (!controller_demo) return "controller_disabled";
    if (!event.key || !strchr(KEYPAD_KEYS, event.key)) return "invalid";
    const char *const key_sources[] = {"PC Keyboard", "Virtual Keypad", "RPi GPIO"};
    bool reaper_key = strchr("123456789A", event.key) != NULL;
    if (presentation.stage && reaper_key &&
        (presentation.stage != 9 || event.source == KEY_VIRTUAL ||
         (!reaper.visible && event.key != '1'))) return NULL;
    bool direction = keypad_direction(event.key);
    bool owns_key = event.source == reaper.held_source && !strcmp(owner, reaper.owner);
    if (event.action == KEY_RELEASE) {
        if (owns_key && event.key == reaper.held_key) reaper.held_key = 0;
        return NULL;
    }
    if (event.action == KEY_REPEAT &&
        (!direction || !owns_key || event.key != reaper.held_key ||
         (event.source != KEY_GPIO && now > reaper.hold_until))) return NULL;
    if (event.action == KEY_PRESS && last_key.key == event.key && now - last_key.timestamp < 110)
        return NULL;
    if (direction && event.action == KEY_REPEAT && now < reaper.next_move) return NULL;
    event.timestamp = now;
    event.event_id = ++next_key_event;
    last_key = event;
    if (event.action == KEY_PRESS) {
        if (reaper_key) record_reaper("key", 0, NULL, "%s 按鍵 %c", key_sources[event.source], event.key);
        else record_event("controller", "%s 按鍵 %c", key_sources[event.source], event.key);
    }
    if (direction) {
        if (!reaper.visible || !sim.running || reaper.swinging) return NULL;
        reaper.mode = REAPER_MANUAL;
        reaper.selected = 0;
        reaper.held_key = event.key;
        reaper.held_source = event.source;
        snprintf(reaper.owner, sizeof(reaper.owner), "%s", owner);
        // Each repeat moves a single step. A delayed browser repeat can expire without leaving
        // automatic movement running, while GPIO emits repeats only while scanning a stable key.
        reaper.hold_until = now + (event.action == KEY_PRESS ? 1600 : 900);
        reaper.next_move = now + 75;
        struct point p = reaper_position();
        if (event.key == '2') p.y -= 4;
        if (event.key == '8') p.y += 4;
        if (event.key == '4') p.x -= 4;
        if (event.key == '6') p.x += 4;
        move_reaper(p, (event.action == KEY_PRESS ? 360 : 220) * sim.speed);
    } else if (event.key == '0') {
        if (sim.running) {
            char *args[] = {"SIM", "pause"};
            return simulation_command(args, 2);
        }
        if (presentation.stage) return run_presentation("42");
        char *args[] = {"SIM", "start", "42", "15", "8", "1"};
        const char *error = simulation_command(args, 6);
        if (!error) last_key = event; /* Initial creation resets transient controller state. */
        return error;
    } else if (event.key == '*' || event.key == '#') {
        if (!sim.configured) {
            controller_result("start_required", "請先建立模擬場景");
        } else {
            int speed = sim.speed + (event.key == '#' ? 1 : -1);
            if (presentation.formal && speed == 3) speed = event.key == '#' ? 4 : 2;
            if (speed >= 1 && speed <= 4) {
                sim.speed = speed;
                record_event("simulation", "控制器設定模擬速度｜%d 倍", speed);
            }
        }
    } else if (event.key >= 'B' && event.key <= 'D') {
        keypad_special(event.key);
    } else if (event.key == '1') {
        if (!reaper.visible) {
            reaper.visible = true;
            if (!reaper.revealed) {
                reaper.revealed = true;
                reaper.summoned_at = (int64_t)time(NULL);
            }
            reaper.result = "summoned";
            record_reaper("summoned", 0, NULL, "死神已召喚");
        }
    } else if (event.key == '9') {
        hide_reaper();
    } else if (event.key == 'A') {
        swing_reaper();
    } else if (!reaper.visible) {
        reaper.result = "hidden";
        record_reaper("hidden", 0, NULL, "請先召喚死神");
    } else if (event.key == '3') {
        struct patient *p = choose_target(reaper.selected, false, false);
        reaper.selected = p ? p->id : 0;
        if (p) {
            reaper.result = "selected";
            record_reaper("selected", p->id, NULL, "選擇 %c%02d 為目標", case_prefix(p), p->number);
        } else {
            reaper.result = "no_target";
            record_reaper("no_target", 0, NULL, "目前沒有可鎖定的病患");
        }
    } else if (event.key == '5') {
        if (!reaper.selected) {
            struct patient *p = choose_target(0, false, false);
            reaper.selected = p ? p->id : 0;
        }
        if (reaper.selected) {
            reaper.mode = reaper.mode == REAPER_TRACKING ? REAPER_MANUAL : REAPER_TRACKING;
            reaper.held_key = 0;
            move_reaper(reaper_position(), 0);
            if (reaper.mode == REAPER_TRACKING) {
                const struct patient *p = patient_by_id(reaper.selected);
                reaper.result = "tracking";
                record_reaper("tracking", p->id, NULL, "鎖定並追蹤 %c%02d", case_prefix(p), p->number);
            } else {
                reaper.result = "selected";
                record_reaper("selected", reaper.selected, NULL, "停止跟隨目前目標");
            }
        } else {
            reaper.result = "no_target";
            record_reaper("no_target", 0, NULL, "目前沒有可鎖定的病患");
        }
    } else if (event.key == '7') {
        reaper.mode = reaper.mode == REAPER_PATROL ? REAPER_MANUAL : REAPER_PATROL;
        reaper.selected = reaper.held_key = 0;
        move_reaper(reaper_position(), 0);
        reaper.result = reaper.mode == REAPER_PATROL ? "patrol" : "manual";
        record_reaper(reaper.result, 0, NULL, "%s",
                      reaper.mode == REAPER_PATROL ? "切換自動巡遊" : "切換手動控制");
    }
    return NULL;
}

static void expire_controls(void);

static void scheduler_tick(void)
{
    expire_controls();
    track_aging();
    check_timeouts();
    simulation_tick();
    observation_tick();
    follow_up_tick();
    finish_returns();
    settle();
    update_congestion();
}

static const char *experiment_command(char **args, int count, struct output *out)
{
    if (!experiment_clock || !sim.running || count < 2) return "transition";
    if (count == 3 && !strcmp(args[1], "step")) {
        int ticks = positive(args[2]);
        if (ticks < 1 || ticks > 4) return "invalid";
        for (int i = 0; i < ticks; ++i) {
            now += 250;
            advance_sim_clock();
            update_usage();
            advance_triage();
            controller_tick();
            scheduler_tick();
        }
    } else if (count == 6 && !strcmp(args[1], "arrival")) {
        int level = positive(args[2]), delay = positive(args[5]);
        if (level < 1 || level > 5 || delay > 2000 ||
            (strcmp(args[3], "0") && strcmp(args[3], "1")) ||
            (strcmp(args[4], "0") && strcmp(args[4], "1")) ||
            (!delay && strcmp(args[5], "0"))) return "invalid";
        if (!spawn_profile(*args[3] == '1', level, *args[4] == '1', delay)) return "capacity";
    } else return "invalid";
    snapshot(out);
    return NULL;
}

static void release_control(int nurse)
{
    struct control *c = &controls[nurse];
    *c = (struct control){.version = c->version + 1};
    record_event("control", "N%02d 交回 Auto，保留任務與資源", nurse);
}

static void expire_controls(void)
{
    for (int i = 1; i <= enabled_nurses; ++i)
        if (controls[i].mode && now >= controls[i].expires) release_control(i);
}

static const char *player_action(char **a)
{
    int n = role(a[1], 'N', enabled_nurses);
    if (!n || !valid_owner(a[2]) || strcmp(a[3], instance)) return "assignment";
    struct control *c = &controls[n];
    const char *action = a[4];
    if (c->version != positive(a[5]) || (c->mode && strcmp(c->owner, a[2]))) return "assignment";
    struct task *t = nurse_task(n);
    if (!strcmp(action, "Assisted") || !strcmp(action, "Manual")) {
        bool guest = !strcmp(a[7], "guest");
        if ((guest && !guests_open) || strlen(a[6]) >= OWNER_SIZE || !sim.configured ||
            (t && !t->auto_managed)) return "transition";
        for (int i = 1; i <= enabled_nurses; ++i)
            if (i != n && !strcmp(controls[i].owner, a[2])) release_control(i);
        c->mode = !strcmp(action, "Manual") ? MANUAL : ASSISTED;
        snprintf(c->owner, sizeof(c->owner), "%s", a[2]);
        snprintf(c->display, sizeof(c->display), "%s", a[6]);
        c->guest = guest;
        ++c->version;
        record_event("control", "N%02d 接管｜%s", n, modes[c->mode]);
    } else if (!c->mode) return "assignment";
    else if (!strcmp(action, "Auto")) {
        release_control(n);
        settle();
        return NULL;
    } else if (!strcmp(action, "claim")) {
        int rank = claim_rank();
        int id = positive(a[8]);
        if (!sim.running || c->mode != MANUAL || t || rank < 2) return "assignment";
        if (!strcmp(a[10], "triage")) {
            struct patient *p = patient_by_id(id);
            if (!p || !offer_triage(p) || priority(&(struct task){.kind=TRIAGE_WORK,.patient=id}) != rank) return "assignment";
            t = start_triage(p, n, true, location_id(a[11]));
            if (!t) return "assignment";
        } else {
            t = task_by_id(id);
            if (!t || !offer_task(t) || strcmp(a[10], kinds[t->kind]) || priority(t) != rank || t->lease != positive(a[9]) ||
                location_id(a[11]) != (t->kind == TRANSPORT ? t->bed : t->location)) return "assignment";
            if (t->kind == TRANSPORT)
                reserve_cart_crew(t, trolley_for_task(t, patient_by_id(t->patient)));
            assign(t, n);
        }
        t->claimed = true;
        record_event("claim", "N%02d 自主領單 #%d", n, t->id);
        accept_task(t, true);
        settle();
    } else if (!strcmp(action, "confirm")) {
        if (!sim.running || !controlled(t) || t->id != positive(a[8]) || t->lease != positive(a[9]) ||
            strcmp(progresses[t->progress], a[10]) || t->handoff) return "assignment";
        if (t->progress == ASSIGNED) accept_task(t, true);
        else {
            if (t->progress < EN_ROUTE || t->progress > PICKED_UP || t->due > sim.clock ||
                (t->kind == TRIAGE_WORK && t->progress == EN_ROUTE)) return "transition";
            enum progress before = t->progress;
            advance_work(t);
            if (t->progress == before && !t->handoff) return "transition";
        }
        settle();
    } else if (strcmp(action, "heartbeat")) return "invalid";
    c->expires = now + 15000;
    return NULL;
}

static const char *command(char *line, struct output *out)
{
    if (!strncmp(line, "EPOCH\t", 6)) {
        char *end = strchr(line + 6, '\t');
        if (!end) return "invalid";
        *end = '\0';
        if (strcmp(line + 6, instance)) return "assignment";
        line = end + 1;
    }
    char *args[12] = {0};
    int count = 0;
    for (char *part = line; part;) {
        if (count == 12) return "invalid";
        args[count++] = part;
        char *end = strchr(part, '\t');
        if (end) *end = '\0';
        part = end ? end + 1 : NULL;
    }
    const char *op = args[0];
    if (presentation.formal && (!strcmp(op, "VISIT") || !strcmp(op, "RELEASE") || !strcmp(op, "REVIEW")))
        return "transition";
    if (!strcmp(op, "PLAYER") && count == 12) {
        const char *error = player_action(args);
        if (error) {
            if (!strcmp(args[4], "claim")) record_event("claim", "領單被拒｜任務或資源已變更");
            return error;
        }
        append(out, "{\"ok\":true}");
    } else if (!strcmp(op, "ACCESS") && count == 4) {
        if (strcmp(args[3], instance)) return "assignment";
        registration_open = !strcmp(args[1], "1");
        guests_open = !strcmp(args[2], "1");
        for (int i = 1; !guests_open && i <= enabled_nurses; ++i)
            if (controls[i].guest) release_control(i);
        record_event("control", "掛號 %s｜訪客接管 %s", registration_open ? "開" : "關", guests_open ? "開" : "關");
        append(out, "{\"ok\":true}");
    } else if (!strcmp(op, "STATE") && count == 1) {
        snapshot(out);
    } else if (!strcmp(op, "KEY") && count == 7) {
        if (strcmp(args[6], instance) || positive(args[5]) != scene || (!scene && strcmp(args[5], "0"))) return "assignment";
        if (strlen(args[1]) != 1 || strlen(args[4]) != 32 ||
            strspn(args[4], "0123456789abcdef") != 32) return "invalid";
        enum key_source source;
        if (!strcmp(args[3], "pc")) source = KEY_PC;
        else if (!strcmp(args[3], "virtual")) source = KEY_VIRTUAL;
        else return "invalid";
        enum key_action action;
        if (!strcmp(args[2], "press")) action = KEY_PRESS;
        else if (!strcmp(args[2], "release")) action = KEY_RELEASE;
        else if (!strcmp(args[2], "repeat")) action = KEY_REPEAT;
        else return "invalid";
        const char *error = handle_key((struct key_event){.key = args[1][0], .action = action, .source = source}, args[4]);
        if (error) return error;
        controller_json(out);
    } else if (!strcmp(op, "REGISTER") && (count == 4 || count == 5)) {
        int location = location_id(args[2]);
        if (!valid_owner(args[1]) || location != WAIT_A || !*args[3] ||
            strlen(args[3]) >= SYMPTOMS || (count == 5 && strlen(args[4]) >= OWNER_SIZE)) return "invalid";
        struct patient *p = patient_by_owner(args[1]);
        if (p && p->status == DISCHARGED) return "closed";
        if (!p) {
            if (!registration_open) return "registration_closed";
            p = new_patient(args[1], args[3], location);
            if (!p) return "capacity";
            if (count == 5) snprintf(p->display, sizeof(p->display), "%s", args[4]);
            ++phone_registrations;
            if (sim.force_phone_help) {
                p->force_er_on_help = true;
                sim.force_phone_help = false;
            }
            if (sim.configured) enroll_phone_patient(p);
            move_patient(p, ENTRY, false, WAIT_A, false);
            record("P%02d 掛號｜%s", p->number, location_names[location]);
            if (presentation.stage == 1 && presentation.formal && presentation.started)
                presentation.focus_patient = p->id;
        }
        patient_json(out, p);
    } else if (!strcmp(op, "HELP") && (count == 3 || (count == 4 && !strcmp(args[3], "nursing")))) {
        struct patient *p = patient_by_id(positive(args[1]));
        if (!p || (strcmp(p->owner, args[2]))) return "not_found";
        struct task *task = count == 4 ? active_patient_task(p->id, NURSING_HELP) : active_aid(p->id);
        if (!task) task = handoff_task(p->id);
        if (!task) {
            if (p->status == DISCHARGED) return "closed";
            task = new_task(count == 4 ? NURSING_HELP : AID, p->location, p->id, MOBILE);
            if (!task) return "capacity";
            task->auto_managed = sim.configured && phone_patient(p);
            if (task->kind == AID) {
                ++p->sos_count;
                buzzer_submit(BUZZER_SOS, task->id, BUZZER_LIVE);
            }
            if (urgent(task->kind) && in_transport(p))
                record_event("rescue", "%c%02d 轉送中保留 SOS #%d｜等待安全交接",
                             case_prefix(p), p->number, task->id);
        }
        settle();
        task_json(out, task);
    } else if (!strcmp(op, "BELL") && count == 1) {
        const struct task *task = bell(DEMO_BUTTON);
        if (!task) return "capacity";
        settle();
        task_json(out, task);
    } else if (!strcmp(op, "EMERGENCY") && count == 2) {
        struct patient *p = patient_by_id(positive(args[1]));
        if (!p || p->status == DISCHARGED) return "not_found";
        struct task *task = active_aid(p->id);
        if (!task) task = handoff_task(p->id);
        if (!task) {
            task = new_task(AID, p->location, p->id, DASHBOARD);
            if (!task) return "capacity";
            buzzer_submit(BUZZER_DEMO, task->id, audio_group(p));
        }
        if (task->source == DASHBOARD && !task->manual && task->progress <= ASSIGNED)
            task->auto_managed = sim.configured;
        settle();
        task_json(out, task);
    } else if (!strcmp(op, "TASK") && (count >= 8 && count <= 11)) {
        if (strcmp(args[7], instance)) return "assignment";
        if (count >= 9 && strcmp(args[8], "0") && strcmp(args[8], "1")) return "invalid";
        if (count == 11 && strcmp(args[10], "0") && strcmp(args[10], "1")) return "invalid";
        return task_action(args, count >= 9 && !strcmp(args[8], "1"), count >= 10 ? args[9] : "none",
                           count == 11 && !strcmp(args[10], "1"), out);
    } else if (!strcmp(op, "REVIEW") && count == 8) {
        return review_action(args, out);
    } else if (!strcmp(op, "CARE_CONFIG") && count == 10) {
        if (!configure_care(args)) return "invalid";
        append(out, "{\"ok\":true}");
    } else if (!strcmp(op, "CARE_DEMO") && count == 3) {
        const char *error = care_demo(args[1], positive(args[2]));
        if (error) return error;
        append(out, "{\"ok\":true}");
    } else if (!strcmp(op, "TRIAGE_START") && count == 4) {
        int nurse = role(args[1], 'N', NURSES);
        struct patient *p = patient_by_id(positive(args[2]));
        if (!nurse || nurse > enabled_nurses || controls[nurse].mode != AUTO ||
            strcmp(args[3], instance)) return "assignment";
        if (!p) return "not_found";
        struct task *task = patient_task(p->id, TRIAGE_WORK);
        if (task && task->nurse == nurse) {
            if (task->progress == ARRIVED || task->progress == EN_ROUTE) staff_takes_task(task);
            task_json(out, task);
        } else {
            if (nurse_task(nurse) || p->status != TRIAGE || p->ambulance ||
                active_aid(p->id) || free_triage() < 0) return "transition";
            task = start_triage(p, nurse, false, free_triage());
            if (!task) return "capacity";
            task_json(out, task);
        }
    } else if (!strcmp(op, "VISIT") && (count == 5 || count == 6)) {
        int doctor = role(args[1], 'D', CLINIC_ROOMS);
        struct patient *p = patient_by_id(positive(args[2]));
        if (!doctor || !p || doctor_jobs[doctor].duty != DOCTOR_IDLE ||
            clinic_occupant(doctor_location(doctor)) != p->id) return "assignment";
        bool specialised = doctor > ROOMS;
        if (!strcmp(args[3], "takeover") && p->auto_managed &&
            (specialised || p->status == CALLED || p->status == CONSULTING)) {
            staff_takes_patient(p);
            if (specialised) {
                const struct task *transfer = active_transfer(p->id);
                if (transfer) staff_takes_task(task_by_id(transfer->id));
                struct task *support = active_patient_task(p->id, CLINICAL_SUPPORT);
                if (support && support->location == doctor_location(doctor)) staff_takes_task(support);
            }
            record_event("simulation", "D%02d 接管 %c%02d 的診療", doctor, case_prefix(p), p->number);
        } else if (!strcmp(args[3], "start")) {
            if (!(specialised ? start_procedure(p) : start_visit(p, doctor))) return "transition";
            staff_takes_patient(p);
        } else if (!strcmp(args[3], "finish")) {
            if (specialised) {
                int urgency = count == 6 ? positive(args[5]) : 2;
                if (!strcmp(args[4], "surgery") && (urgency < 1 || urgency > 3)) return "invalid";
                if (!finish_procedure(p, args[4], urgency)) return "transition";
            } else {
                if (strcmp(args[4], "bed") && strcmp(args[4], "leave")) return "invalid";
                if (!finish_visit(p, doctor, !strcmp(args[4], "bed"))) return "transition";
            }
            staff_takes_patient(p);
        } else return "transition";
        settle();
        patient_json(out, p);
    } else if (!strcmp(op, "RELEASE") && count == 3) {
        int doctor = role(args[1], 'D', CLINIC_ROOMS);
        struct patient *p = patient_by_id(positive(args[2]));
        if (!p) return "not_found";
        if (!doctor || doctor != p->primary_doctor || !resource_enabled(doctor_location(doctor)) ||
            doctor_jobs[doctor].duty != DOCTOR_IDLE) return "assignment";
        const struct patient *other = patient_by_id(clinic_occupant(doctor_location(doctor)));
        if (other && (other->status == CONSULTING || other->status == RESUSCITATING || other->status == OPERATING))
            return "transition";
        if (!release_bed(p, args[1])) return "transition";
        staff_takes_patient(p);
        settle();
        patient_json(out, p);
    } else if (!strcmp(op, "RESOURCES") && count == 7) {
        const char *error = configure_resources(args);
        if (error) return error;
        append(out, "{\"ok\":true}");
    } else if (!strcmp(op, "EXPERIMENT")) {
        return experiment_command(args, count, out);
    } else if (!strcmp(op, "PRESENTATION")) {
        const char *error = presentation_command(args, count);
        if (error) return error;
        presentation_json(out);
    } else if (!strcmp(op, "SIM")) {
        const char *error = simulation_command(args, count);
        if (error) return error;
        simulation_json(out);
    } else if (!strcmp(op, "DEMO") && count == 2) {
        if (presentation.stage) return "presentation_active";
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
    unsigned generation;
    char *line, *reply;
    struct key_event key;
    enum keypad_status keypad;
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

static void enqueue(struct event *event)
{
    event->generation = atomic_load(&generation);
    pthread_cond_init(&event->finished, NULL);
    pthread_mutex_lock(&mutex);
    while (count == QUEUE_SIZE) pthread_cond_wait(&space, &mutex);
    queue[(head + count++) % QUEUE_SIZE] = event;
    atomic_fetch_add(&enqueued, 1);
    pthread_cond_signal(&available);
    while (!event->done) pthread_cond_wait(&event->finished, &mutex);
    pthread_mutex_unlock(&mutex);
    pthread_cond_destroy(&event->finished);
}

void submit_event(enum event_type type, char *line, char *reply)
{
    struct event event = {.type = type, .line = line, .reply = reply};
    enqueue(&event);
}

void submit_keypad(char key, enum key_action action)
{
    struct event event = {.type = KEYPAD_INPUT, .key = {.key = key, .action = action, .source = KEY_GPIO}};
    enqueue(&event);
}

void submit_keypad_status(enum keypad_status status)
{
    struct event event = {.type = KEYPAD_STATUS, .keypad = status};
    enqueue(&event);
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

        if (!experiment_clock || !now) {
            now = monotonic_ms();
            advance_sim_clock();
            update_usage();
            advance_triage();
            controller_tick();
        }
        expire_controls();
        bool state_request = event->type == NETWORK && !strcmp(event->line, "STATE");
        if (event->generation != atomic_load(&generation) && event->type != KEYPAD_STATUS && !state_request) {
            if (event->reply) snprintf(event->reply, REPLY_SIZE, "{\"error\":\"assignment\"}");
        } else if (event->type == NETWORK) {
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
        } else if (event->type == KEYPAD_INPUT) {
            handle_key(event->key, "gpio");
        } else if (event->type == KEYPAD_STATUS) {
            keypad_status = event->keypad;
            if (keypad_status == KEYPAD_ERROR && reaper.held_source == KEY_GPIO) reaper.held_key = 0;
            const char *const labels[] = {"停用", "GPIO 鍵盤已連線｜邊緣事件", "GPIO 鍵盤已連線｜輪詢", "GPIO 鍵盤初始化或讀取失敗"};
            record_event("gpio", "%s", labels[keypad_status]);
        } else if (!experiment_clock) {
            scheduler_tick();
        }

        pthread_mutex_lock(&mutex);
        atomic_fetch_add(&processed, 1);
        event->done = true;
        pthread_cond_signal(&event->finished);
        pthread_mutex_unlock(&mutex);
    }
    return NULL;
}

static int congestion_setting(const char *name, int fallback, int maximum)
{
    const char *value = getenv(name);
    if (!value) return fallback;
    int result = positive(value);
    if (result > 0 && result <= maximum) return result;
    fprintf(stderr, "Invalid %s\n", name);
    exit(EXIT_FAILURE);
}

void core_start(int timeout_seconds, int walk_seconds, bool demo, int cooldown, int duration)
{
    controller_demo = demo;
    const char *experiment = getenv("ER_EXPERIMENT");
    experiment_clock = demo && experiment && !strcmp(experiment, "1");
    const char *strategy = getenv("ER_NURSE_STRATEGY");
    const char *model = getenv("ER_ROUTINE_TIMING");
    if (model && strcmp(model, "fixed") && strcmp(model, "route")) {
        fputs("Invalid ER_ROUTINE_TIMING\n", stderr);
        exit(EXIT_FAILURE);
    }
    route_timing = model && !strcmp(model, "route");
    const char *roles = getenv("ER_ROLE_AWARE");
    role_aware = roles && !strcmp(roles, "1");
    yellow_threshold = congestion_setting("ER_CONGESTION_YELLOW", 5, PATIENTS);
    red_threshold = congestion_setting("ER_CONGESTION_RED", 10, PATIENTS);
    load_queue_reference = congestion_setting("ER_LOAD_QUEUE_REFERENCE", 10, PATIENTS);
    load_wait_seconds = congestion_setting("ER_LOAD_WAIT_SECONDS", 120, 3600);
    up_ms = congestion_setting("ER_CONGESTION_UP_MS", 3000, 60000);
    down_ms = congestion_setting("ER_CONGESTION_DOWN_MS", 5000, 60000);
    if (yellow_threshold >= red_threshold) {
        fputs("Congestion yellow threshold must be below red\n", stderr);
        exit(EXIT_FAILURE);
    }
    if (strategy && !strcmp(strategy, "fixed-order")) { dispatch_strategy = FIXED; role_aware = true; }
    else if (strategy && !strcmp(strategy, "eat")) dispatch_strategy = EAT;
    else if (strategy && !strcmp(strategy, "ect")) dispatch_strategy = ECT;
    else if (strategy && strcmp(strategy, "original")) {
        fputs("Invalid ER_NURSE_STRATEGY (expected original, fixed-order, eat or ect)\n", stderr);
        exit(EXIT_FAILURE);
    }
    attack_cooldown_ms = cooldown;
    attack_duration_ms = duration;
    reset_controller();
    ack_timeout = timeout_seconds;
    walk_ms = walk_seconds * 1000;
    struct timespec wall;
    clock_gettime(CLOCK_REALTIME, &wall);
    instance_start = (uint64_t)wall.tv_sec * UINT64_C(1000000000) + (uint64_t)wall.tv_nsec;
    snprintf(instance, sizeof(instance), "%" PRIu64 "-0", instance_start);
    if (pthread_create(&scheduler, NULL, schedule, NULL)) {
        fputs("Unable to start scheduler\n", stderr);
        exit(EXIT_FAILURE);
    }
}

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
#define TASKS 256
#define EVENTS 30
#define NURSES 5
#define ROOMS 3
#define BEDS 10
#define SYMPTOMS 481
#define OWNER_SIZE 65

enum location { WAIT_A, ROOM_1, ROOM_2, ROOM_3, RESUS, SURGERY, STATION, BED_1 };
enum patient_status { TRIAGE, WAITING, CALLED, CONSULTING, WAIT_BED, IN_BED, DISCHARGED };
enum kind { AID, ON_SITE, ESCORT };
enum progress { QUEUED, ASSIGNED, EN_ROUTE, ARRIVED, DONE };

struct patient {
    int id;
    int number;
    char owner[OWNER_SIZE];
    char symptoms[SYMPTOMS];
    enum patient_status status;
    int location, destination, level, preferred_room;
    bool needs_bed;
    int64_t registered, started;
    int bed_order;
};

struct task {
    int id;
    enum kind kind;
    enum progress progress;
    int patient, location, nurse, lease;
    int64_t created, assigned, accepted, arrived;
    bool reminded;
};

struct history {
    int64_t time;
    char message[160];
};

static struct patient patients[PATIENTS];
static struct task tasks[TASKS];
static struct history history[EVENTS];
static int rooms[ROOMS], beds[BEDS];
static int history_count, revision, scene, next_case, next_task, next_lease, next_bed_order;
static int next_number = 1, ack_timeout;
static int64_t now;
static char instance[64];

static const char *const locations[] = {
    "A", "R1", "R2", "R3", "ER", "OR", "NS", "B01", "B02", "B03", "B04", "B05",
    "B06", "B07", "B08", "B09", "B10"
};
static const char *const location_names[] = {
    "候診區 A", "診療室 1", "診療室 2", "診療室 3", "急救室", "手術室", "護理站",
    "B01", "B02", "B03", "B04", "B05", "B06", "B07", "B08", "B09", "B10"
};
static const char *const statuses[] = {
    "triage", "waiting", "called", "consulting", "wait_bed", "bed", "discharged"
};
static const char *const kinds[] = { "aid", "site", "escort" };
static const char *const kind_names[] = { "緊急評估", "現場求助", "一般帶位" };
static const char *const progresses[] = { "queued", "assigned", "en_route", "arrived", "done" };
static const int nurse_order[NURSES] = { 3, 4, 1, 2, 5 };
static const int room_order[ROOMS] = { 1, 0, 2 };

static int64_t monotonic_ms(void)
{
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static void record(const char *format, ...)
{
    struct history *entry = &history[history_count++ % EVENTS];
    va_list args;
    va_start(args, format);
    vsnprintf(entry->message, sizeof(entry->message), format, args);
    va_end(args);
    entry->time = (int64_t)time(NULL);
    ++revision;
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
            .started = -1, .location = location, .destination = -1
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

static struct task *active_aid(int patient)
{
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (task->id && task->patient == patient && task->kind != ESCORT && task->progress != DONE)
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

static struct task *new_task(enum kind kind, int location, int patient)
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
            .created = now, .accepted = -1, .arrived = -1
        };
        struct patient *p = patient_by_id(patient);
        if (p) record("P%02d｜%s｜%s", p->number, location_names[location], kind_names[kind]);
        else record("%s｜%s", location_names[location], kind_names[kind]);
    }
    return slot;
}

static void assign(struct task *task, int nurse)
{
    task->nurse = nurse;
    task->lease = ++next_lease;
    task->assigned = now;
    task->progress = ASSIGNED;
    task->reminded = false;
    record("%s #%d 指派給 N%02d", kind_names[task->kind], task->id, nurse);
}

static int free_nurse(int except)
{
    for (int i = 0; i < NURSES; ++i)
        if (nurse_order[i] != except && !nurse_task(nurse_order[i])) return nurse_order[i];
    return 0;
}

static void dispatch(void)
{
    for (;;) {
        struct task *next = NULL;
        for (int i = 0; i < TASKS; ++i) {
            struct task *t = &tasks[i];
            if (!t->id || t->progress != QUEUED) continue;
            if (!next || (next->kind == ESCORT && t->kind != ESCORT) ||
                ((next->kind == ESCORT) == (t->kind == ESCORT) && t->id < next->id)) next = t;
        }
        if (!next) return;
        int nurse = free_nurse(0);
        if (!nurse && next->kind != ESCORT) {
            for (int i = 0; i < NURSES; ++i) {
                struct task *lower = nurse_task(nurse_order[i]);
                if (!lower || lower->kind != ESCORT || lower->progress != ASSIGNED) continue;
                nurse = lower->nurse;
                lower->progress = QUEUED;
                lower->nurse = 0;
                record("一般帶位 #%d 退回隊列，釋出 N%02d", lower->id, nurse);
                break;
            }
        }
        if (!nurse) return;
        assign(next, nurse);
    }
}

static void check_timeouts(void)
{
    for (int i = 0; i < TASKS; ++i) {
        struct task *task = &tasks[i];
        if (!task->id || task->progress != ASSIGNED || now - task->assigned < ack_timeout * 1000)
            continue;
        if (!task->reminded) {
            task->reminded = true;
            record("N%02d 的任務 #%d 接單逾時", task->nurse, task->id);
        }
        int replacement = free_nurse(task->nurse);
        if (replacement) assign(task, replacement);
    }
}

static void call_next(void)
{
    for (int i = 0; i < ROOMS; ++i) {
        int room = room_order[i];
        if (rooms[room]) continue;
        struct patient *next = NULL;
        for (int j = 0; j < PATIENTS; ++j) {
            struct patient *p = &patients[j];
            if (!p->id || p->status != WAITING ||
                (p->preferred_room && p->preferred_room != room + 1) || active_aid(p->id)) continue;
            if (!next || p->level < next->level ||
                (p->level == next->level && p->id < next->id)) next = p;
        }
        if (!next) break;
        next->status = CALLED;
        next->destination = ROOM_1 + room;
        rooms[room] = next->id;
        record("叫號 P%02d｜請至%s", next->number, location_names[next->destination]);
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
        beds[i] = next->id;
        next->status = IN_BED;
        next->location = BED_1 + i;
        record("P%02d 入住 %s", next->number, locations[next->location]);
    }
}

static void settle(void)
{
    dispatch();
    call_next();
    fill_beds();
}

static struct task *bell(void)
{
    for (int i = 0; i < TASKS; ++i) {
        if (tasks[i].id && tasks[i].kind == ON_SITE && tasks[i].progress != DONE &&
            !tasks[i].patient) return &tasks[i];
    }
    return new_task(ON_SITE, WAIT_A, 0);
}

static void triage(struct patient *p, int level, bool bed)
{
    p->level = level;
    p->needs_bed = bed;
    if (p->status == TRIAGE) p->status = WAITING;
    record("P%02d 檢傷更新為第 %d 級", p->number, level);
}

static void reset_demo(const char *preset)
{
    memset(patients, 0, sizeof(patients));
    memset(tasks, 0, sizeof(tasks));
    memset(rooms, 0, sizeof(rooms));
    memset(beds, 0, sizeof(beds));
    history_count = 0;
    ++scene;
    next_number = 7;
    record("已載入展示場景");
    if (!strcmp(preset, "routine")) return;
    if (!strcmp(preset, "consult")) {
        next_number = 6;
        struct patient *waiting = new_patient("@waiting", "展示用候診病患", WAIT_A);
        waiting->status = WAITING;
        waiting->level = 4;
        waiting->preferred_room = 2;
        next_number = 8;
        struct patient *p = new_patient("@p08", "展示用診療案件", ROOM_2);
        p->status = CONSULTING;
        p->level = 3;
        p->started = now;
        rooms[1] = p->id;
        record("D02 正在診療 P08");
        return;
    }
    struct patient *p = new_patient("@p07", "展示用求助病患", WAIT_A);
    p->level = 3;
    struct task *escort = new_task(ESCORT, WAIT_A, p->id);
    assign(escort, 3);
    for (int i = 1; i < NURSES; ++i) {
        struct patient *other = new_patient("@escort", "展示用帶位病患", WAIT_A);
        struct task *busy = new_task(ESCORT, WAIT_A, other->id);
        assign(busy, nurse_order[i]);
        busy->progress = ARRIVED;
        busy->accepted = now;
        busy->arrived = now;
    }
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

static void patient_json(struct output *out, const struct patient *p)
{
    int64_t wait = ((p->started < 0 ? now : p->started) - p->registered) / 1000;
    append(out, "{\"id\":%d,\"code\":\"P%02d\",\"status\":\"%s\",\"location\":\"%s\","
           "\"destination\":", p->id, p->number, statuses[p->status], locations[p->location]);
    if (p->destination < 0) append(out, "null");
    else json_string(out, locations[p->destination]);
    append(out, ",\"level\":%d,\"needs_bed\":%s,\"wait_seconds\":%" PRId64
           ",\"waiting_clock\":%s,\"owner\":", p->level, p->needs_bed ? "true" : "false", wait,
           p->started < 0 && p->status != DISCHARGED ? "true" : "false");
    json_string(out, p->owner);
    append(out, ",\"symptoms\":");
    json_string(out, p->symptoms);
    append(out, "}");
}

static void task_json(struct output *out, const struct task *t)
{
    const struct patient *p = patient_by_id(t->patient);
    append(out, "{\"id\":%d,\"kind\":\"%s\",\"status\":\"%s\",\"location\":\"%s\","
           "\"patient_id\":%d,\"patient\":", t->id, kinds[t->kind], progresses[t->progress],
           locations[t->location], t->patient);
    if (p) append(out, "\"P%02d\"", p->number);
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
    append(out, "}");
}

static void snapshot(struct output *out)
{
    append(out, "{\"instance\":\"%s\",\"revision\":%d,\"scene\":%d,\"patients\":[",
           instance, revision, scene);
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
    for (int i = 0; i < BEDS; ++i)
        append(out, "%s{\"location\":\"%s\",\"patient_id\":%d}", i ? "," : "",
               locations[BED_1 + i], beds[i]);
    append(out, "],\"resources\":[{\"location\":\"ER\",\"status\":\"standby\"},"
           "{\"location\":\"OR\",\"status\":\"standby\"}],\"staff\":[");
    for (int i = 1; i <= NURSES; ++i) {
        const struct task *task = nurse_task(i);
        append(out, "%s{\"id\":\"N%02d\",\"kind\":\"nurse\",\"status\":\"%s\"}",
               i == 1 ? "" : ",", i, task ? progresses[task->progress] : "available");
    }
    for (int i = 1; i <= 6; ++i)
        append(out, ",{\"id\":\"D%02d\",\"kind\":\"%s\",\"status\":\"%s\"}", i,
               i <= 3 ? "doctor" : "specialist", i <= 3 && rooms[i - 1] ? "busy" : "available");
    append(out, "],\"events\":[");
    for (int i = 0; i < history_count && i < EVENTS; ++i) {
        const struct history *event = &history[(history_count - 1 - i) % EVENTS];
        append(out, "%s{\"time\":%" PRId64 ",\"message\":", i ? "," : "", event->time);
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
    if (!strcmp(action, "accept")) {
        if (task->progress == ASSIGNED) {
            task->progress = EN_ROUTE;
            task->accepted = now;
            record("N%02d 已接單並出發｜任務 #%d", nurse, task->id);
        }
    } else if (!strcmp(action, "arrive")) {
        if (task->progress < EN_ROUTE) return "transition";
        if (task->progress == EN_ROUTE) {
            task->progress = ARRIVED;
            task->arrived = now;
            record("N%02d 已確認抵達%s｜任務 #%d", nurse, location_names[task->location], task->id);
        }
    } else if (!strcmp(action, "link")) {
        if (task->kind != ON_SITE || task->progress != ARRIVED) return "transition";
        struct patient *p = patient_by_id(positive(args[5]));
        if (!p || p->location != task->location || p->status == DISCHARGED) return "location";
        if (task->patient && task->patient != p->id) return "transition";
        if (!task->patient) {
            if (active_aid(p->id)) return "active_aid";
            task->patient = p->id;
            record("N%02d 確認現場求助病患為 P%02d", nurse, p->number);
        }
    } else if (!strcmp(action, "complete")) {
        if (task->progress < ARRIVED || (task->kind == ON_SITE && !task->patient))
            return "transition";
        int level = positive(args[5]);
        if ((strcmp(args[5], "0") && (level < 1 || level > 5)) ||
            (strcmp(args[6], "0") && strcmp(args[6], "1"))) return "invalid";
        if (task->progress == ARRIVED) {
            struct patient *p = patient_by_id(task->patient);
            if (p && level && p->status != DISCHARGED && task->kind != ESCORT)
                triage(p, level, !strcmp(args[6], "1"));
            task->progress = DONE;
            record("N%02d 完成%s｜任務 #%d", nurse, kind_names[task->kind], task->id);
        }
    } else return "invalid";
    settle();
    task_json(out, task);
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
            record("P%02d 掛號｜%s", p->number, location_names[location]);
        }
        patient_json(out, p);
    } else if (!strcmp(op, "HELP") && count == 3) {
        struct patient *p = patient_by_id(positive(args[1]));
        if (!p || (strcmp(p->owner, args[2]))) return "not_found";
        struct task *task = active_aid(p->id);
        if (!task) {
            if (p->status == DISCHARGED) return "closed";
            task = new_task(AID, p->location, p->id);
            if (!task) return "capacity";
        }
        settle();
        task_json(out, task);
    } else if (!strcmp(op, "TASK") && count == 8) {
        if (strcmp(args[7], instance)) return "assignment";
        return task_action(args, out);
    } else if (!strcmp(op, "TRIAGE") && count == 5) {
        int nurse = role(args[1], 'N', NURSES);
        int level = positive(args[3]);
        struct patient *p = patient_by_id(positive(args[2]));
        if (!nurse || !level || level > 5 || (strcmp(args[4], "0") && strcmp(args[4], "1")))
            return "invalid";
        if (!p) return "not_found";
        if (nurse_task(nurse) || p->status != TRIAGE) return "transition";
        triage(p, level, !strcmp(args[4], "1"));
        settle();
        patient_json(out, p);
    } else if (!strcmp(op, "VISIT") && count == 5) {
        int doctor = role(args[1], 'D', ROOMS);
        struct patient *p = patient_by_id(positive(args[2]));
        if (!doctor || !p || rooms[doctor - 1] != p->id) return "assignment";
        if (!strcmp(args[3], "start") && p->status == CALLED) {
            p->status = CONSULTING;
            p->location = p->destination;
            p->destination = -1;
            p->started = now;
            record("D%02d 開始診療 P%02d", doctor, p->number);
        } else if (!strcmp(args[3], "finish") && p->status == CONSULTING) {
            if (strcmp(args[4], "bed") && strcmp(args[4], "leave")) return "invalid";
            rooms[doctor - 1] = 0;
            p->status = !strcmp(args[4], "bed") ? WAIT_BED : DISCHARGED;
            if (p->status == WAIT_BED) {
                p->location = WAIT_A;
                p->bed_order = ++next_bed_order;
            }
            record("D%02d 完成 P%02d 診療｜%s", doctor, p->number,
                   p->status == WAIT_BED ? "等待病床" : "離院");
        } else return "transition";
        settle();
        patient_json(out, p);
    } else if (!strcmp(op, "RELEASE") && count == 3) {
        if (!role(args[1], 'N', NURSES) && !role(args[1], 'D', 6)) return "assignment";
        struct patient *p = patient_by_id(positive(args[2]));
        if (!p || p->status != IN_BED || active_aid(p->id)) return "transition";
        beds[p->location - BED_1] = 0;
        p->status = DISCHARGED;
        record("%s 釋出 %s｜P%02d 離院", args[1], locations[p->location], p->number);
        settle();
        patient_json(out, p);
    } else if (!strcmp(op, "DEMO") && count == 2) {
        if (strcmp(args[1], "consult") && strcmp(args[1], "routine") &&
            strcmp(args[1], "preempt")) return "invalid";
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
        if (event->type == NETWORK) {
            struct output out = { event->reply, REPLY_SIZE };
            const char *error = command(event->line, &out);
            if (error || !out.remaining)
                snprintf(event->reply, REPLY_SIZE, "{\"error\":\"%s\"}", error ? error : "capacity");
        } else if (event->type == BELL) {
            const struct task *task = bell();
            settle();
            if (event->reply) {
                struct output out = { event->reply, REPLY_SIZE };
                if (task) task_json(&out, task);
                else append(&out, "{\"error\":\"capacity\"}");
            }
        } else {
            check_timeouts();
        }

        pthread_mutex_lock(&mutex);
        event->done = true;
        pthread_cond_signal(&event->finished);
        pthread_mutex_unlock(&mutex);
    }
    return NULL;
}

void core_start(int timeout_seconds)
{
    ack_timeout = timeout_seconds;
    struct timespec wall;
    clock_gettime(CLOCK_REALTIME, &wall);
    snprintf(instance, sizeof(instance), "%jd-%ld", (intmax_t)wall.tv_sec, wall.tv_nsec);
    if (pthread_create(&scheduler, NULL, schedule, NULL)) {
        fputs("Unable to start scheduler\n", stderr);
        exit(EXIT_FAILURE);
    }
}

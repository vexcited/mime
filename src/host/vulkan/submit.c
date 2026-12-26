#include "submit.h"

#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "await.h"

#define JOBS 8u
#define CALL_MAX 4096u
#define JOB_ARENA 32768u
#define BUSY_NS 200000u /* submits closer than this are worth a thread. */
#define SPIN_NS 50000u

typedef struct Job {
  MvkSubmit submit;
  _Alignas(16) uint8_t call[CALL_MAX];
  _Alignas(16) uint8_t arena[JOB_ARENA];
} Job;

typedef struct MvkSubmits {
  MvkConnection *conn;
  pthread_t thread;
  pthread_mutex_t lock;
  pthread_cond_t work;
  bool running;
  bool stop;
  uint32_t awake;
  uint64_t last; /* when a submit last came. */
  _Alignas(64) uint64_t sent;
  _Alignas(64) uint64_t done;
  Job jobs[JOBS];
} MvkSubmits;

static bool wait_for_work(MvkSubmits *s, uint64_t done)
{
  if (mvk_await(&s->sent, done, SPIN_NS))
    return true;

  pthread_mutex_lock(&s->lock);
  __atomic_store_n(&s->awake, 0, __ATOMIC_SEQ_CST);
  while (__atomic_load_n(&s->sent, __ATOMIC_SEQ_CST) == done && !s->stop)
    pthread_cond_wait(&s->work, &s->lock);
  __atomic_store_n(&s->awake, 1, __ATOMIC_SEQ_CST);
  bool more = __atomic_load_n(&s->sent, __ATOMIC_ACQUIRE) != done;
  pthread_mutex_unlock(&s->lock);
  return more;
}

static void *submit_main(void *arg)
{
  MvkSubmits *s = arg;
  mime_set_thread_name("mime-vk-submit");
  mvk_raise_thread_priority();
  uint64_t done = 0;
  while (wait_for_work(s, done)) {
    mvk_submit_run(s->conn, &s->jobs[done % JOBS].submit);
    __atomic_store_n(&s->done, ++done, __ATOMIC_RELEASE);
  }
  return nullptr;
}

static MvkSubmits *submits_start(MvkConnection *c)
{
  if (c->submits)
    return c->submits->running ? c->submits : nullptr;
  MvkSubmits *s = aligned_alloc(64, sizeof(*s));
  if (!s)
    return nullptr;
  memset(s, 0, offsetof(MvkSubmits, jobs));
  s->conn = c;
  s->awake = 1;
  pthread_mutex_init(&s->lock, nullptr);
  pthread_cond_init(&s->work, nullptr);
  c->submits = s;
  s->running = sysconf(_SC_NPROCESSORS_ONLN) >= 6 &&
    !pthread_create(&s->thread, nullptr, submit_main, s);
  return s->running ? s : nullptr;
}

MvkSubmit *mvk_submit_room(MvkCall *call, MvkDecoder *d)
{
  MvkConnection *c = call->conn;
  size_t size = (size_t)(call->in.end - call->in.start);
  if (size > CALL_MAX || (!call->more && !c->submits))
    return nullptr;
  MvkSubmits *s = submits_start(c);
  if (!s)
    return nullptr;

  uint64_t now = mime_now_ns();
  bool busy = now - s->last < BUSY_NS;
  s->last = now;
  /* waking the thread is for a caller that has other work meanwhile. */
  if (!busy ||
      (!call->more && !__atomic_load_n(&s->awake, __ATOMIC_RELAXED)))
    return nullptr;

  if (s->sent - __atomic_load_n(&s->done, __ATOMIC_ACQUIRE) == JOBS)
    mvk_submit_wait(c, s->sent - JOBS + 1);
  Job *job = &s->jobs[s->sent % JOBS];
  memcpy(job->call, call->in.start, size);
  *d = (MvkDecoder){
    job->call, job->call, job->call + size, 0, c, job->arena, 0, JOB_ARENA
  };
  return &job->submit;
}

uint64_t mvk_submit_ticket(const MvkConnection *c)
{
  return c->submits->sent + 1;
}

void mvk_submit_send(MvkConnection *c)
{
  MvkSubmits *s = c->submits;
  __atomic_store_n(&s->sent, s->sent + 1, __ATOMIC_SEQ_CST);
  if (!__atomic_load_n(&s->awake, __ATOMIC_SEQ_CST)) {
    pthread_mutex_lock(&s->lock);
    pthread_cond_signal(&s->work);
    pthread_mutex_unlock(&s->lock);
  }
}

void mvk_submit_wait(MvkConnection *c, uint64_t ticket)
{
  MvkSubmits *s = c->submits;
  if (!s)
    return;
  ticket = MIME_MIN(ticket, s->sent);
  for (uint64_t done;
       (done = __atomic_load_n(&s->done, __ATOMIC_ACQUIRE)) < ticket;)
    if (!mvk_await(&s->done, done, SPIN_NS))
      sched_yield();
}

void mvk_submit_close(MvkConnection *c)
{
  MvkSubmits *s = c->submits;
  if (!s)
    return;
  mvk_submit_wait(c, ~0ull);
  if (s->running) {
    pthread_mutex_lock(&s->lock);
    s->stop = true;
    pthread_cond_signal(&s->work);
    pthread_mutex_unlock(&s->lock);
    pthread_join(s->thread, nullptr);
  }
  pthread_cond_destroy(&s->work);
  pthread_mutex_destroy(&s->lock);
  free(s);
  c->submits = nullptr;
}

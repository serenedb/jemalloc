#include "test/jemalloc_test.h"

#ifdef __linux__
#	include <fcntl.h>
#	include <sys/resource.h>
#	include <sys/wait.h>
#	include "jemalloc/internal/jemalloc_init.h"

const char *malloc_conf_2_conf_harder;

static int go[2];

static bool
limit_address_space(void) {
	int fd = open("/proc/self/statm", O_RDONLY);
	if (fd == -1) {
		return true;
	}
	char    buf[64];
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0) {
		return true;
	}
	buf[n] = '\0';
	rlim_t size = (rlim_t)strtoul(buf, NULL, 10)
	    * (rlim_t)sysconf(_SC_PAGESIZE);
	struct rlimit limit = {size, size};
	return setrlimit(RLIMIT_AS, &limit) != 0;
}

static test_status_t
child_status(pid_t pid) {
	int   status;
	pid_t waited;
	do {
		waited = waitpid(pid, &status, 0);
	} while (waited == -1 && errno == EINTR);
	if (waited != pid || !WIFEXITED(status)) {
		return test_status_fail;
	}
	return (test_status_t)WEXITSTATUS(status);
}

static unsigned
arena_of(void *p) {
	unsigned arena;
	size_t   sz = sizeof(arena);
	if (mallctl("arenas.lookup", &arena, &sz, &p, sizeof(p)) != 0) {
		_exit(test_status_fail);
	}
	return arena;
}

typedef struct {
	int   cpu;
	void *result;
} thd_alloc_arg_t;

static void *
thd_alloc(void *varg) {
	thd_alloc_arg_t *arg = (thd_alloc_arg_t *)varg;
	char             c;
	if ((arg->cpu >= 0 && os_cpu_set_affinity(arg->cpu))
	    || read(go[0], &c, 1) != 1) {
		return NULL;
	}
	arg->result = mallocx(64, MALLOCX_TCACHE_NONE);
	return NULL;
}

static void *
alloc_on_new_thread(int cpu) {
	thd_alloc_arg_t arg = {cpu, NULL};
	thd_t           thd;
	if (pipe(go) != 0) {
		_exit(test_status_fail);
	}
	thd_create(&thd, thd_alloc, &arg);
	if (limit_address_space()) {
		_exit(test_status_skip);
	}
	if (write(go[1], "x", 1) != 1) {
		_exit(test_status_fail);
	}
	thd_join(thd, NULL);
	return arg.result;
}

#	ifdef JEMALLOC_HAVE_SCHED_SETAFFINITY
static bool
arena_initialized(unsigned ind) {
	char   name[64];
	bool   initialized;
	size_t sz = sizeof(initialized);
	malloc_snprintf(name, sizeof(name), "arena.%u.initialized", ind);
	if (mallctl(name, &initialized, &sz, NULL, 0) != 0) {
		_exit(test_status_fail);
	}
	return initialized;
}

static int
pin_to_cpu_without_arena(void) {
	if (!PERCPU_ARENA_ENABLED(opt_percpu_arena)) {
		return -1;
	}
	unsigned cpus[64];
	unsigned n = os_cpu_affinity_cpus(cpus, sizeof(cpus) / sizeof(cpus[0]));
	for (unsigned i = 0; i < n; i++) {
		if (!os_cpu_set_affinity((int)cpus[i])
		    && !arena_initialized(percpu_arena_choose())) {
			return (int)cpus[i];
		}
	}
	return -1;
}
#	endif
#endif

TEST_BEGIN(test_boot_without_address_space) {
#ifdef __linux__
	pid_t pid = fork();
	assert_d_ge(pid, 0, "Unexpected fork() failure");
	if (pid == 0) {
		if (malloc_init_state != malloc_init_uninitialized) {
			_exit(test_status_fail);
		}
		malloc_conf_2_conf_harder = "abort:false";
		if (limit_address_space()) {
			_exit(test_status_skip);
		}
		_exit(mallocx(1, 0) == NULL ? test_status_pass
		                            : test_status_fail);
	}
	test_status_t status = child_status(pid);
	test_skip_if(status == test_status_skip);
	expect_d_eq(status, test_status_pass, "Boot without address space");
#else
	test_skip("Requires Linux address space limits");
#endif
}
TEST_END

TEST_BEGIN(test_new_thread_without_address_space) {
#ifdef __linux__
	pid_t pid = fork();
	assert_d_ge(pid, 0, "Unexpected fork() failure");
	if (pid == 0) {
		malloc_conf_2_conf_harder =
		    "abort:false,background_thread:false,dss:disabled,"
		    "narenas:4,percpu_arena:disabled,retain:true";
		void *p = mallocx(64, MALLOCX_TCACHE_NONE);
		if (p == NULL || arena_of(p) != 0) {
			_exit(test_status_fail);
		}
		void *q = alloc_on_new_thread(-1);
		_exit(q != NULL && arena_of(q) == 0 ? test_status_pass
		                                    : test_status_fail);
	}
	test_status_t status = child_status(pid);
	test_skip_if(status == test_status_skip);
	expect_d_eq(
	    status, test_status_pass, "A new thread without address space");
#else
	test_skip("Requires Linux address space limits");
#endif
}
TEST_END

TEST_BEGIN(test_percpu_new_thread_without_address_space) {
#if defined(__linux__) && defined(JEMALLOC_HAVE_SCHED_SETAFFINITY)
	test_skip_if(!have_percpu_arena);

	pid_t pid = fork();
	assert_d_ge(pid, 0, "Unexpected fork() failure");
	if (pid == 0) {
		malloc_conf_2_conf_harder =
		    "abort:false,background_thread:false,dss:disabled,"
		    "narenas:default,percpu_arena:percpu,retain:true";
		if (mallocx(64, MALLOCX_TCACHE_NONE | MALLOCX_ARENA(0))
		    == NULL) {
			_exit(test_status_fail);
		}
		int cpu = pin_to_cpu_without_arena();
		if (cpu < 0) {
			_exit(test_status_skip);
		}
		void *q = alloc_on_new_thread(cpu);
		_exit(q != NULL && arena_of(q) == 0 ? test_status_pass
		                                    : test_status_fail);
	}
	test_status_t status = child_status(pid);
	test_skip_if(status == test_status_skip);
	expect_d_eq(status, test_status_pass,
	    "A new thread on a CPU without its arena");
#else
	test_skip("Requires Linux CPU affinity support");
#endif
}
TEST_END

TEST_BEGIN(test_percpu_migration_without_address_space) {
#if defined(__linux__) && defined(JEMALLOC_HAVE_SCHED_SETAFFINITY)
	test_skip_if(!have_percpu_arena);

	pid_t pid = fork();
	assert_d_ge(pid, 0, "Unexpected fork() failure");
	if (pid == 0) {
		malloc_conf_2_conf_harder =
		    "abort:false,background_thread:false,dss:disabled,"
		    "narenas:default,percpu_arena:percpu,retain:true,"
		    "tcache:true";
		void *p = mallocx(64, 0);
		if (p == NULL) {
			_exit(test_status_fail);
		}
		unsigned arena = arena_of(p);
		if (pin_to_cpu_without_arena() < 0
		    || mallctl("thread.tcache.flush", NULL, NULL, NULL, 0) != 0
		    || limit_address_space()) {
			_exit(test_status_skip);
		}
		void *q = mallocx(64, 0);
		_exit(q != NULL && arena_of(q) == arena ? test_status_pass
		                                        : test_status_fail);
	}
	test_status_t status = child_status(pid);
	test_skip_if(status == test_status_skip);
	expect_d_eq(
	    status, test_status_pass, "Moving to a CPU without its arena");
#else
	test_skip("Requires Linux CPU affinity support");
#endif
}
TEST_END

int
main(void) {
	return test_no_malloc_init(test_boot_without_address_space,
	    test_new_thread_without_address_space,
	    test_percpu_new_thread_without_address_space,
	    test_percpu_migration_without_address_space);
}

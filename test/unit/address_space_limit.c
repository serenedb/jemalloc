#include "test/jemalloc_test.h"

#ifdef __linux__
#	include <fcntl.h>
#	include <sys/resource.h>
#	include <sys/wait.h>
#	include "jemalloc/internal/jemalloc_init.h"

const char *malloc_conf_2_conf_harder;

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

int
main(void) {
	return test_no_malloc_init(test_boot_without_address_space);
}

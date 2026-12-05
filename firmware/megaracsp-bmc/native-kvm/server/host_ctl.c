#define _GNU_SOURCE
#include "host_ctl.h"
#include "util.h"
#include "video.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static struct {
	const char *power_helper;
	bool last_power_known;
	bool last_power_on;
	pthread_mutex_t power_lock;
} host_ctl = {
	.power_lock = PTHREAD_MUTEX_INITIALIZER,
};

int host_ctl_init(const char *power_helper)
{
	if (power_helper != NULL && access(power_helper, X_OK) < 0) {
		kvm_log("power helper is not executable: %s", power_helper);
		return -1;
	}
	host_ctl.power_helper = power_helper;
	if (host_ctl.power_helper != NULL) {
		bool initial_power_on;
		if (host_ctl_refresh_power_status(&initial_power_on) < 0)
			kvm_log("warning: cannot read initial host power status: %s", strerror(errno));
	}
	return 0;
}

bool host_ctl_has_power_helper(void)
{
	return host_ctl.power_helper != NULL;
}

int host_ctl_run_power(const char *action, char *output, size_t output_size)
{
	const char *helper = host_ctl.power_helper;
	int pipe_fds[2] = {-1, -1};
	pid_t pid;
	int status;
	size_t used = 0;
	int result = -1;

	if (helper == NULL) {
		errno = ENOSYS;
		return -1;
	}
	if (output != NULL && (output_size < 2 || pipe2(pipe_fds, O_CLOEXEC) < 0))
		return -1;
	pthread_mutex_lock(&host_ctl.power_lock);
	pid = fork();
	if (pid == 0) {
		if (output != NULL) {
			if (dup2(pipe_fds[1], STDOUT_FILENO) < 0)
				_exit(126);
		}
		execl(helper, helper, action, (char *)NULL);
		_exit(127);
	}
	if (pid < 0)
		goto out;
	if (output != NULL) {
		close(pipe_fds[1]);
		pipe_fds[1] = -1;
		while (used + 1 < output_size) {
			ssize_t count = read(pipe_fds[0], output + used, output_size - used - 1);
			if (count < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if (count == 0)
				break;
			used += (size_t)count;
		}
		output[used] = '\0';
	}
	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR)
			goto out;
	}
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
		result = 0;
		if (strcmp(action, "status") != 0)
			video_reset_state();
	} else {
		errno = EIO;
	}
out:
	if (pipe_fds[0] >= 0)
		close(pipe_fds[0]);
	if (pipe_fds[1] >= 0)
		close(pipe_fds[1]);
	pthread_mutex_unlock(&host_ctl.power_lock);
	return result;
}

int host_ctl_refresh_power_status(bool *power_on)
{
	char status_text[16];
	bool on;
	if (host_ctl_run_power("status", status_text, sizeof(status_text)) < 0)
		return -1;
	if (strcmp(status_text, "on\n") == 0)
		on = true;
	else if (strcmp(status_text, "off\n") == 0)
		on = false;
	else {
		errno = EPROTO;
		return -1;
	}
	pthread_mutex_lock(&host_ctl.power_lock);
	if (!host_ctl.last_power_known || host_ctl.last_power_on != on) {
		host_ctl.last_power_known = true;
		host_ctl.last_power_on = on;
		video_reset_state();
	}
	pthread_mutex_unlock(&host_ctl.power_lock);
	*power_on = on;
	return 0;
}

int host_ctl_read_post_codes(char *output, size_t output_size)
{
	int pipe_fd[2];
	pid_t child;
	size_t used = 0;
	if (output_size == 0 || pipe2(pipe_fd, O_CLOEXEC) < 0)
		return -1;
	child = fork();
	if (child < 0) {
		close(pipe_fd[0]);
		close(pipe_fd[1]);
		return -1;
	}
	if (child == 0) {
		if (dup2(pipe_fd[1], STDOUT_FILENO) < 0)
			_exit(126);
		execl("/usr/local/bin/bioscode", "bioscode", "0", (char *)NULL);
		_exit(127);
	}
	close(pipe_fd[1]);
	while (used + 1 < output_size) {
		ssize_t count = read(pipe_fd[0], output + used, output_size - used - 1);
		if (count < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (count == 0)
			break;
		used += (size_t)count;
	}
	close(pipe_fd[0]);
	while (waitpid(child, NULL, 0) < 0 && errno == EINTR)
		;
	output[used] = '\0';
	return used == 0 ? -1 : 0;
}

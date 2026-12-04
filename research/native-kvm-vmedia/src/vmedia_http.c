#include "vmedia_http.h"

#include "http_response.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define VMEDIA_OUTPUT_MAX 1024

static pthread_mutex_t vmedia_lock = PTHREAD_MUTEX_INITIALIZER;

static int decode_form_value(const char *body, size_t body_length, const char *name,
	char *output, size_t output_size)
{
	size_t name_length = strlen(name);
	size_t position = 0;
	while (position < body_length) {
		size_t end = position;
		size_t value_start;
		size_t output_length = 0;
		while (end < body_length && body[end] != '&')
			end++;
		if (end - position <= name_length || memcmp(body + position, name, name_length) != 0 ||
		    body[position + name_length] != '=') {
			position = end + (end < body_length);
			continue;
		}
		value_start = position + name_length + 1;
		for (size_t index = value_start; index < end; index++) {
			unsigned char character = (unsigned char)body[index];
			if (character == '+')
				character = ' ';
			else if (character == '%') {
				unsigned value;
				if (index + 2 >= end || sscanf(body + index + 1, "%2x", &value) != 1)
					return -1;
				character = (unsigned char)value;
				index += 2;
			}
			if (character == '\0' || output_length + 1 >= output_size)
				return -1;
			output[output_length++] = (char)character;
		}
		output[output_length] = '\0';
		return 0;
	}
	return -1;
}

static bool valid_text(const char *text, size_t maximum, bool path)
{
	size_t length = strlen(text);
	if (length == 0 || length > maximum || strstr(text, "..") != NULL)
		return false;
	for (size_t index = 0; index < length; index++) {
		unsigned char character = (unsigned char)text[index];
		if (!(isalnum(character) || strchr(path ? "._/-" : "._@%+=,-", character) != NULL))
			return false;
	}
	return true;
}

static int run_helper(const char *helper, char *const arguments[], char output[VMEDIA_OUTPUT_MAX])
{
	int pipe_fds[2] = {-1, -1};
	pid_t child;
	int status;
	size_t used = 0;
	if (helper == NULL || pipe(pipe_fds) < 0)
		return -1;
	pthread_mutex_lock(&vmedia_lock);
	child = fork();
	if (child == 0) {
		close(pipe_fds[0]);
		if (dup2(pipe_fds[1], STDOUT_FILENO) < 0)
			_exit(126);
		close(pipe_fds[1]);
		execv(helper, arguments);
		_exit(127);
	}
	close(pipe_fds[1]);
	pipe_fds[1] = -1;
	if (child < 0)
		goto out;
	for (;;) {
		ssize_t count = read(pipe_fds[0], output + used, VMEDIA_OUTPUT_MAX - used - 1);
		if (count < 0 && errno == EINTR)
			continue;
		if (count <= 0 || used + (size_t)count == VMEDIA_OUTPUT_MAX - 1)
			break;
		used += (size_t)count;
	}
	output[used] = '\0';
	while (waitpid(child, &status, 0) < 0) {
		if (errno != EINTR)
			goto out;
	}
	close(pipe_fds[0]);
	pipe_fds[0] = -1;
	pthread_mutex_unlock(&vmedia_lock);
	return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
out:
	if (pipe_fds[0] >= 0)
		close(pipe_fds[0]);
	if (pipe_fds[1] >= 0)
		close(pipe_fds[1]);
	pthread_mutex_unlock(&vmedia_lock);
	return -1;
}

static bool media_type_from_path(const char *path, const char **type, bool *mount)
{
	static const char prefix[] = "/api/v1/vmedia/remote/";
	const char *suffix;
	if (strncmp(path, prefix, sizeof(prefix) - 1) != 0)
		return false;
	suffix = path + sizeof(prefix) - 1;
	if (strncmp(suffix, "cd/", 3) == 0) *type = "cd";
	else if (strncmp(suffix, "floppy/", 7) == 0) *type = "floppy";
	else if (strncmp(suffix, "hd/", 3) == 0) *type = "hd";
	else return false;
	suffix = strchr(suffix, '/');
	if (suffix == NULL) return false;
	suffix++;
	if (strcmp(suffix, "mount") == 0) { *mount = true; return true; }
	if (strcmp(suffix, "unmount") == 0) { *mount = false; return true; }
	return false;
}

static bool valid_image_index(const char *text)
{
	unsigned value = 0;
	if (*text == '\0')
		return false;
	while (*text != '\0') {
		if (!isdigit((unsigned char)*text) || value > 25)
			return false;
		value = value * 10U + (unsigned)(*text++ - '0');
	}
	return value <= 255;
}

bool vmedia_http_handle(int fd, const char *helper, const char *method,
	const char *path, const char *body, size_t body_length)
{
	char output[VMEDIA_OUTPUT_MAX] = {0};
	const char *type;
	bool mount;
	if (strcmp(path, "/api/v1/vmedia/remote/hd/images") == 0) {
		char *const arguments[] = {(char *)helper, "hdd-images", NULL};
		if (strcmp(method, "GET") != 0)
			http_send_response(fd, 405, "Method Not Allowed", "text/plain", "method not allowed\n", 19);
		else if (run_helper(helper, arguments, output) < 0)
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "HDD image discovery failed\n", 27);
		else
			http_send_response(fd, 200, "OK", "application/json", output, strlen(output));
		return true;
	}
	if (strcmp(path, "/api/v1/vmedia/remote/hd/redirect") == 0) {
		char image_index[4];
		char *arguments[] = {(char *)helper, "hdd-redirect", "start", image_index, NULL};
		if (strcmp(method, "POST") != 0)
			http_send_response(fd, 405, "Method Not Allowed", "text/plain", "method not allowed\n", 19);
		else if (decode_form_value(body, body_length, "image_index", image_index, sizeof(image_index)) < 0 ||
			 !valid_image_index(image_index))
			http_send_response(fd, 400, "Bad Request", "text/plain", "invalid HDD image index\n", 24);
		else if (run_helper(helper, arguments, output) < 0)
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "HDD redirect start failed\n", 26);
		else
			http_send_response(fd, 202, "Accepted", "application/json", "{\"state\":\"redirecting\"}\n", 24);
		return true;
	}
	if (strcmp(path, "/api/v1/vmedia/remote/hd/redirect/stop") == 0) {
		char *const arguments[] = {(char *)helper, "hdd-redirect", "stop", NULL};
		if (strcmp(method, "POST") != 0)
			http_send_response(fd, 405, "Method Not Allowed", "text/plain", "method not allowed\n", 19);
		else if (body_length != 0)
			http_send_response(fd, 400, "Bad Request", "text/plain", "stop has no body\n", 17);
		else if (run_helper(helper, arguments, output) < 0)
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "HDD redirect stop failed\n", 25);
		else
			http_send_response(fd, 204, "No Content", "text/plain", NULL, 0);
		return true;
	}
	if (strcmp(path, "/api/v1/vmedia/remote") == 0) {
		char *const arguments[] = {(char *)helper, "status", NULL};
		if (strcmp(method, "GET") != 0) {
			http_send_response(fd, 405, "Method Not Allowed", "text/plain", "method not allowed\n", 19);
		} else if (run_helper(helper, arguments, output) < 0) {
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "remote media unavailable\n", 23);
		} else {
			http_send_response(fd, 200, "OK", "application/json", output, strlen(output));
		}
		return true;
	}
	if (!media_type_from_path(path, &type, &mount))
		return false;
	if (strcmp(method, "POST") != 0) {
		http_send_response(fd, 405, "Method Not Allowed", "text/plain", "method not allowed\n", 19);
		return true;
	}
	if (!mount) {
		char *const arguments[] = {(char *)helper, "unmount", (char *)type, NULL};
		if (body_length != 0)
			http_send_response(fd, 400, "Bad Request", "text/plain", "unmount has no body\n", 20);
		else if (run_helper(helper, arguments, output) < 0)
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "unmount failed\n", 15);
		else
			http_send_response(fd, 204, "No Content", "text/plain", NULL, 0);
		return true;
	}
	{
		char protocol[6], server[256], share_path[190], image[256], username[63] = {0};
		char password[32] = {0}, domain[256] = {0};
		char *arguments[] = {(char *)helper, "mount", (char *)type, protocol, server, share_path, image,
			username, password, domain, NULL};
		if (decode_form_value(body, body_length, "protocol", protocol, sizeof(protocol)) < 0 ||
		    decode_form_value(body, body_length, "server", server, sizeof(server)) < 0 ||
		    decode_form_value(body, body_length, "path", share_path, sizeof(share_path)) < 0 ||
		    decode_form_value(body, body_length, "image", image, sizeof(image)) < 0 ||
		    (strcmp(protocol, "nfs") != 0 && strcmp(protocol, "cifs") != 0) ||
		    !valid_text(server, 255, false) || !valid_text(share_path, 189, true) || !valid_text(image, 255, false) ||
		    (strcmp(protocol, "nfs") == 0 && share_path[0] != '/')) {
			http_send_response(fd, 400, "Bad Request", "text/plain", "invalid mount request\n", 22);
			return true;
		}
		if (decode_form_value(body, body_length, "username", username, sizeof(username)) < 0 && body_length != 0)
			username[0] = '\0';
		if (decode_form_value(body, body_length, "password", password, sizeof(password)) < 0 && body_length != 0)
			password[0] = '\0';
		if (decode_form_value(body, body_length, "domain", domain, sizeof(domain)) < 0 && body_length != 0)
			domain[0] = '\0';
		if (!valid_text(username, 62, false) && username[0] != '\0') {
			http_send_response(fd, 400, "Bad Request", "text/plain", "invalid username\n", 17);
			return true;
		}
		if (!valid_text(password, 31, false) && password[0] != '\0') {
			http_send_response(fd, 400, "Bad Request", "text/plain", "invalid password\n", 17);
			return true;
		}
		if (!valid_text(domain, 255, false) && domain[0] != '\0') {
			http_send_response(fd, 400, "Bad Request", "text/plain", "invalid domain\n", 15);
			return true;
		}
		if (strcmp(protocol, "nfs") == 0 && (username[0] != '\0' || password[0] != '\0' || domain[0] != '\0')) {
			http_send_response(fd, 400, "Bad Request", "text/plain", "NFS does not use credentials\n", 29);
			return true;
		}
		if (strcmp(protocol, "cifs") == 0 && (username[0] == '\0' || password[0] == '\0')) {
			http_send_response(fd, 400, "Bad Request", "text/plain", "CIFS requires credentials\n", 26);
			return true;
		}
		if (run_helper(helper, arguments, output) < 0)
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "mount failed\n", 13);
		else
			http_send_response(fd, 202, "Accepted", "application/json", "{\"state\":\"mounting\"}\n", 21);
	}
	return true;
}

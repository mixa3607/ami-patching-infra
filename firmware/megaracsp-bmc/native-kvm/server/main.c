#define _GNU_SOURCE
#include "host_ctl.h"
#include "http.h"
#include "input_iusb.h"
#include "util.h"
#include "video.h"
#include "vmedia.h"

#include <arpa/inet.h>
#include <errno.h>
#include <getopt.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_CLIENTS 32

static pthread_mutex_t clients_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t clients_done = PTHREAD_COND_INITIALIZER;
static unsigned active_clients;

static void *client_thread(void *argument)
{
	int fd = (int)(intptr_t)argument;
	http_handle_client(fd);
	close(fd);
	pthread_mutex_lock(&clients_lock);
	active_clients--;
	pthread_cond_signal(&clients_done);
	pthread_mutex_unlock(&clients_lock);
	return NULL;
}

static void release_resources(void)
{
	vmedia_shutdown();
	input_shutdown();
	video_shutdown();
	http_shutdown();
}

static void signal_handler(int signal_number)
{
	(void)signal_number;
	kvm_stopping = 1;
}

static void usage(const char *program)
{
	fprintf(stderr, "usage: %s [--bind IPv4] [--port PORT] [--web-root PATH] [--video-device PATH] "
		"[--usb-device PATH] [--jpeg-mode-path PATH] [--jpeg-quality 0..11] "
		"[--auth-file PATH] [--power-helper PATH] [--adopt-adviserd PID | --adopt-file PATH] "
		"[--no-input]\n", program);
}

int main(int argc, char **argv)
{
	const char *bind_address = "0.0.0.0";
	const char *video_device = "/dev/videocap";
	const char *usb_device = "/dev/usb";
	const char *jpeg_mode_path = "/proc/ractrends/videocap/jpeg_enable";
	const char *jpeg_quality_path = "/proc/sys/ractrends/videocap/JPEGTableSelector";
	const char *adopt_file = NULL;
	const char *web_root = NULL;
	const char *auth_file = NULL;
	const char *power_helper = NULL;
	unsigned long port = 8080;
	unsigned long adopt_pid_value = 0;
	unsigned long jpeg_quality = 7;
	bool no_input = false;
	struct sockaddr_in address;
	struct sigaction action;
	int listen_fd = -1;
	int option;
	int enabled = 1;
	static const struct option options[] = {
		{"bind", required_argument, NULL, 'b'}, {"port", required_argument, NULL, 'p'},
		{"video-device", required_argument, NULL, 'v'}, {"usb-device", required_argument, NULL, 'u'},
		{"jpeg-mode-path", required_argument, NULL, 'j'}, {"no-input", no_argument, NULL, 'n'},
		{"jpeg-quality-path", required_argument, NULL, 'q'},
		{"jpeg-quality", required_argument, NULL, 'Q'},
		{"adopt-adviserd", required_argument, NULL, 'a'},
		{"adopt-file", required_argument, NULL, 'f'},
		{"web-root", required_argument, NULL, 'w'},
		{"auth-file", required_argument, NULL, 'A'},
		{"power-helper", required_argument, NULL, 'P'},
		{"help", no_argument, NULL, 'h'}, {NULL, 0, NULL, 0}
	};

	while ((option = getopt_long(argc, argv, "b:p:v:u:j:q:Q:a:f:w:A:P:nh", options, NULL)) != -1) {
		switch (option) {
		case 'b': bind_address = optarg; break;
		case 'p': {
			char *end;
			port = strtoul(optarg, &end, 10);
			if (*end != '\0' || port == 0 || port > 65535) { usage(argv[0]); return EXIT_FAILURE; }
			break;
		}
		case 'v': video_device = optarg; break;
		case 'u': usb_device = optarg; break;
		case 'j': jpeg_mode_path = optarg; break;
		case 'q': jpeg_quality_path = optarg; break;
		case 'Q': {
			char *end;
			jpeg_quality = strtoul(optarg, &end, 10);
			if (*end != '\0' || jpeg_quality > 11) { usage(argv[0]); return EXIT_FAILURE; }
			break;
		}
		case 'a': {
			char *end;
			adopt_pid_value = strtoul(optarg, &end, 10);
			if (*end != '\0' || adopt_pid_value == 0 || adopt_pid_value > 0x7fffffffUL) {
				usage(argv[0]);
				return EXIT_FAILURE;
			}
			break;
		}
		case 'f':
			if (adopt_file != NULL) {
				usage(argv[0]);
				return EXIT_FAILURE;
			}
			adopt_file = optarg;
			break;
		case 'w': web_root = optarg; break;
		case 'A': auth_file = optarg; break;
		case 'P': power_helper = optarg; break;
		case 'n': no_input = true; break;
		case 'h': usage(argv[0]); return EXIT_SUCCESS;
		default: usage(argv[0]); return EXIT_FAILURE;
		}
	}
	if (optind != argc) { usage(argv[0]); return EXIT_FAILURE; }
	if ((no_input && (adopt_pid_value != 0 || adopt_file != NULL)) ||
	    (adopt_pid_value != 0 && adopt_file != NULL)) {
		kvm_log("--no-input, --adopt-adviserd, and --adopt-file are mutually exclusive input modes");
		return EXIT_FAILURE;
	}
	if (http_init(web_root, auth_file) < 0)
		return EXIT_FAILURE;
	if (host_ctl_init(power_helper) < 0) {
		release_resources();
		return EXIT_FAILURE;
	}
	vmedia_init();
	if (!http_has_auth()) {
		kvm_log("SECURITY WARNING: ami-kvm-server has no authentication and accepts input from any reachable client");
		if (host_ctl_has_power_helper())
			kvm_log("SECURITY WARNING: unauthenticated clients can also control host power");
	}
	kvm_log("adviserd and the vendor KVM/VNC service MUST NOT run concurrently with this server");
	if (adopt_pid_value != 0) {
		if (input_adopt_adviserd((pid_t)adopt_pid_value, usb_device) < 0) {
			kvm_log("cannot adopt adviserd PID %lu: %s", adopt_pid_value, strerror(errno));
			release_resources();
			return EXIT_FAILURE;
		}
	} else if (adopt_file != NULL) {
		if (input_adopt_file(adopt_file, usb_device) < 0) {
			kvm_log("cannot adopt HID records from %s: %s", adopt_file, strerror(errno));
			release_resources();
			return EXIT_FAILURE;
		}
	}
	if (video_init(video_device, jpeg_mode_path, jpeg_quality_path, (unsigned)jpeg_quality) < 0) {
		release_resources();
		return EXIT_FAILURE;
	}
	if (!no_input && adopt_pid_value == 0 && adopt_file == NULL) {
		if (input_init_direct(usb_device) < 0) {
			kvm_log("cannot reserve/configure iUSB HID interfaces: %s", strerror(errno));
			release_resources();
			return EXIT_FAILURE;
		}
	} else if (no_input) {
		kvm_log("input disabled: /dev/usb will not be opened");
	} else {
		kvm_log("input enabled with inherited iUSB reservation records");
	}

	signal(SIGPIPE, SIG_IGN);
	memset(&action, 0, sizeof(action));
	action.sa_handler = signal_handler;
	sigemptyset(&action.sa_mask);
	sigaction(SIGINT, &action, NULL);
	sigaction(SIGTERM, &action, NULL);

	listen_fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (listen_fd < 0 || setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled)) < 0) {
		kvm_log("cannot create listening socket: %s", strerror(errno));
		if (listen_fd >= 0)
			close(listen_fd);
		release_resources();
		return EXIT_FAILURE;
	}
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_port = htons((uint16_t)port);
	if (inet_pton(AF_INET, bind_address, &address.sin_addr) != 1) {
		kvm_log("invalid IPv4 bind address: %s", bind_address);
		close(listen_fd);
		release_resources();
		return EXIT_FAILURE;
	}
	if (bind(listen_fd, (struct sockaddr *)&address, sizeof(address)) < 0 || listen(listen_fd, 16) < 0) {
		kvm_log("cannot listen on %s:%lu: %s", bind_address, port, strerror(errno));
		close(listen_fd);
		release_resources();
		return EXIT_FAILURE;
	}
	kvm_log("listening on http://%s:%lu/", bind_address, port);

	while (!kvm_stopping) {
		struct pollfd pfd = {.fd = listen_fd, .events = POLLIN};
		int ready = poll(&pfd, 1, 500);
		int client;
		pthread_t thread;
		if (ready < 0) {
			if (errno == EINTR || kvm_stopping)
				continue;
			kvm_log("poll failed: %s", strerror(errno));
			break;
		}
		if (ready == 0)
			continue;
		client = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC);
		if (client < 0) {
			if (errno == EINTR || kvm_stopping)
				continue;
			kvm_log("accept failed: %s", strerror(errno));
			break;
		}
		pthread_mutex_lock(&clients_lock);
		if (active_clients >= MAX_CLIENTS) {
			pthread_mutex_unlock(&clients_lock);
			http_send_response(client, 503, "Service Unavailable", "text/plain", "busy\n", 5);
			close(client);
			continue;
		}
		active_clients++;
		pthread_mutex_unlock(&clients_lock);
		if (pthread_create(&thread, NULL, client_thread, (void *)(intptr_t)client) != 0) {
			close(client);
			pthread_mutex_lock(&clients_lock);
			active_clients--;
			pthread_cond_signal(&clients_done);
			pthread_mutex_unlock(&clients_lock);
			continue;
		}
		pthread_detach(thread);
	}
	close(listen_fd);
	pthread_mutex_lock(&clients_lock);
	while (active_clients != 0)
		pthread_cond_wait(&clients_done, &clients_lock);
	pthread_mutex_unlock(&clients_lock);
	release_resources();
	kvm_log("ami-kvm-server stopped cleanly");
	return EXIT_SUCCESS;
}

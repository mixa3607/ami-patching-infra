#define _GNU_SOURCE
#include "http.h"
#include "host_ctl.h"
#include "input_iusb.h"
#include "rfb.h"
#include "util.h"
#include "video.h"
#include "vmedia.h"
#include "ws.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

static int web_root_fd = -1;

static const char index_html[] =
"<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>AMI KVM</title><style>html,body{margin:0;height:100%;background:#111;color:#ddd;font:14px sans-serif}"
"body{display:grid;place-items:center;overflow:hidden}#screen{max-width:100vw;max-height:100vh;outline:none;image-rendering:auto}"
"#status{position:fixed;left:8px;top:8px;padding:5px 8px;background:#000b;border-radius:3px;pointer-events:none}</style></head>"
"<body><img id=screen tabindex=0 alt='BMC video'><div id=status>connecting</div><script>"
"const img=document.getElementById('screen'),status=document.getElementById('status');let oldUrl='',mods=0,buttons=0,pendingMouse=null,mouseBusy=false,keyChain=Promise.resolve();"
"const held=new Set();const codes={Escape:0x29,Digit1:0x1e,Digit2:0x1f,Digit3:0x20,Digit4:0x21,Digit5:0x22,Digit6:0x23,Digit7:0x24,Digit8:0x25,Digit9:0x26,Digit0:0x27,Minus:0x2d,Equal:0x2e,Backspace:0x2a,Tab:0x2b,Space:0x2c,Enter:0x28,BracketLeft:0x2f,BracketRight:0x30,Backslash:0x31,Semicolon:0x33,Quote:0x34,Backquote:0x35,Comma:0x36,Period:0x37,Slash:0x38,CapsLock:0x39,F1:0x3a,F2:0x3b,F3:0x3c,F4:0x3d,F5:0x3e,F6:0x3f,F7:0x40,F8:0x41,F9:0x42,F10:0x43,F11:0x44,F12:0x45,PrintScreen:0x46,ScrollLock:0x47,Pause:0x48,Insert:0x49,Home:0x4a,PageUp:0x4b,Delete:0x4c,End:0x4d,PageDown:0x4e,ArrowRight:0x4f,ArrowLeft:0x50,ArrowDown:0x51,ArrowUp:0x52,NumLock:0x53,NumpadDivide:0x54,NumpadMultiply:0x55,NumpadSubtract:0x56,NumpadAdd:0x57,NumpadEnter:0x58,Numpad1:0x59,Numpad2:0x5a,Numpad3:0x5b,Numpad4:0x5c,Numpad5:0x5d,Numpad6:0x5e,Numpad7:0x5f,Numpad8:0x60,Numpad9:0x61,Numpad0:0x62,NumpadDecimal:0x63,IntlBackslash:0x64,ContextMenu:0x65};"
"for(let i=0;i<26;i++)codes['Key'+String.fromCharCode(65+i)]=4+i;"
"const modCodes={ControlLeft:1,ShiftLeft:2,AltLeft:4,MetaLeft:8,ControlRight:16,ShiftRight:32,AltRight:64,MetaRight:128};"
"function report(){const b=new Uint8Array(8);b[0]=mods;let i=2;for(const k of held){if(i<8)b[i++]=k}keyChain=keyChain.then(()=>fetch('/input/keyboard',{method:'POST',body:b,cache:'no-store'})).catch(()=>{})}"
"function key(e,down){if(modCodes[e.code]){if(down)mods|=modCodes[e.code];else mods&=~modCodes[e.code]}else if(codes[e.code]){if(down){if(held.size<6)held.add(codes[e.code])}else held.delete(codes[e.code])}else return;e.preventDefault();if(!e.repeat)report()}"
"addEventListener('keydown',e=>key(e,true));addEventListener('keyup',e=>key(e,false));"
"function mouse(e,wheel=0){const r=img.getBoundingClientRect();if(!r.width||!r.height)return;const x=Math.max(0,Math.min(r.width-1,e.clientX-r.left));const y=Math.max(0,Math.min(r.height-1,e.clientY-r.top));pendingMouse=`x=${x|0}&y=${y|0}&width=${r.width|0}&height=${r.height|0}&buttons=${buttons}&wheel=${wheel}`}"
"setInterval(async()=>{if(pendingMouse!==null&&!mouseBusy){mouseBusy=true;const b=pendingMouse;pendingMouse=null;try{await fetch('/input/mouse',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b,cache:'no-store'})}catch(e){}mouseBusy=false}},16);"
"img.onmousemove=e=>mouse(e);img.onmousedown=e=>{buttons=e.buttons;mouse(e);img.focus();e.preventDefault()};img.onmouseup=e=>{buttons=e.buttons;mouse(e);e.preventDefault()};img.onwheel=e=>{mouse(e,Math.max(-127,Math.min(127,Math.sign(e.deltaY))));e.preventDefault()};img.oncontextmenu=e=>e.preventDefault();"
"function release(){mods=buttons=0;held.clear();const z=new Uint8Array(8);navigator.sendBeacon('/input/keyboard',z);navigator.sendBeacon('/input/mouse','x=0&y=0&width=1&height=1&buttons=0&wheel=0')}"
"addEventListener('blur',()=>{release();report()});addEventListener('pagehide',release);"
"async function frames(){while(true){try{const r=await fetch('/frame.jpg?t='+Date.now(),{cache:'no-store'});if(!r.ok)throw Error(r.status);const b=await r.blob(),u=URL.createObjectURL(b);img.src=u;if(oldUrl)URL.revokeObjectURL(oldUrl);oldUrl=u;status.textContent='connected'}catch(e){status.textContent='video unavailable';await new Promise(r=>setTimeout(r,500))}}}img.focus();frames();"
"</script></body></html>";

int http_init(const char *web_root, const char *auth_file)
{
	http_clear_auth();
	if (web_root != NULL) {
		char path[1024];
		int length = snprintf(path, sizeof(path), "%s/novnc", web_root);
		if (length < 0 || (size_t)length >= sizeof(path)) {
			kvm_log("cannot open noVNC web root %s/novnc: path too long", web_root);
			return -1;
		}
		web_root_fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		if (web_root_fd < 0) {
			kvm_log("cannot open noVNC web root %s/novnc: %s", web_root, strerror(errno));
			return -1;
		}
	}
	if (auth_file != NULL && http_load_auth_file(auth_file) < 0) {
		kvm_log("cannot load root-only Basic Auth file %s", auth_file);
		http_shutdown();
		return -1;
	}
	return 0;
}

void http_shutdown(void)
{
	if (web_root_fd >= 0) {
		close(web_root_fd);
		web_root_fd = -1;
	}
	http_clear_auth();
}

static const char *mime_type(const char *path)
{
	const char *extension = strrchr(path, '.');
	if (extension == NULL) return "application/octet-stream";
	if (strcmp(extension, ".html") == 0) return "text/html; charset=utf-8";
	if (strcmp(extension, ".js") == 0) return "text/javascript; charset=utf-8";
	if (strcmp(extension, ".css") == 0) return "text/css; charset=utf-8";
	if (strcmp(extension, ".json") == 0) return "application/json";
	if (strcmp(extension, ".svg") == 0) return "image/svg+xml";
	if (strcmp(extension, ".png") == 0) return "image/png";
	if (strcmp(extension, ".gif") == 0) return "image/gif";
	if (strcmp(extension, ".ico") == 0) return "image/x-icon";
	if (strcmp(extension, ".woff") == 0) return "font/woff";
	if (strcmp(extension, ".woff2") == 0) return "font/woff2";
	if (strcmp(extension, ".mp3") == 0) return "audio/mpeg";
	return "application/octet-stream";
}

static int open_web_file(const char *request_path, char *clean_path, size_t clean_size)
{
	const char *relative = request_path + 7;
	const char *query = strchr(relative, '?');
	size_t length = query == NULL ? strlen(relative) : (size_t)(query - relative);
	char *component;
	char *next;
	int directory;
	int result = -1;
	if (strncmp(request_path, "/novnc/", 7) != 0 || length == 0 || length >= clean_size ||
	    memchr(relative, '%', length) != NULL || memchr(relative, '\\', length) != NULL ||
	    memchr(relative, '#', length) != NULL)
		return -1;
	memcpy(clean_path, relative, length);
	clean_path[length] = '\0';
	directory = fcntl(web_root_fd, F_DUPFD_CLOEXEC, 0);
	if (directory < 0)
		return -1;
	component = clean_path;
	for (;;) {
		int opened;
		next = strchr(component, '/');
		if (next != NULL)
			*next = '\0';
		if (component[0] == '\0' || strcmp(component, ".") == 0 || strcmp(component, "..") == 0)
			goto out;
		opened = openat(directory, component, O_RDONLY | O_NOFOLLOW | O_CLOEXEC |
			(next == NULL ? 0 : O_DIRECTORY));
		if (opened < 0)
			goto out;
		close(directory);
		directory = opened;
		if (next == NULL) {
			struct stat metadata;
			if (fstat(directory, &metadata) == 0 && S_ISREG(metadata.st_mode)) {
				result = directory;
				directory = -1;
			}
			break;
		}
		*next = '/';
		component = next + 1;
	}
out:
	if (directory >= 0)
		close(directory);
	return result;
}

static void serve_web_file(int client_fd, const char *request_path)
{
	char clean_path[256];
	char header[512];
	uint8_t buffer[8192];
	struct stat metadata;
	int file_fd = open_web_file(request_path, clean_path, sizeof(clean_path));
	int length;
	if (file_fd < 0 || fstat(file_fd, &metadata) < 0 || metadata.st_size < 0) {
		if (file_fd >= 0) close(file_fd);
		http_send_response(client_fd, 404, "Not Found", "text/plain", "not found\n", 10);
		return;
	}
	length = snprintf(header, sizeof(header),
		"HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %llu\r\n"
		"Cache-Control: no-cache\r\nConnection: close\r\nX-Content-Type-Options: nosniff\r\n\r\n",
		mime_type(clean_path), (unsigned long long)metadata.st_size);
	if (length > 0 && (size_t)length < sizeof(header) && kvm_send_all(client_fd, header, (size_t)length) == 0) {
		for (;;) {
			ssize_t count = read(file_fd, buffer, sizeof(buffer));
			if (count < 0 && errno == EINTR)
				continue;
			if (count <= 0 || kvm_send_all(client_fd, buffer, (size_t)count) < 0)
				break;
		}
	}
	close(file_fd);
}

static void serve_kvm_status(int fd)
{
	char body[128];
	int length = snprintf(body, sizeof(body),
		"{\"video\":\"%s\",\"input\":\"%s\",\"power_control\":%s}\n",
		video_is_online() ? "active" : "unavailable",
		input_is_enabled() ? "enabled" : "disabled",
		host_ctl_has_power_helper() ? "true" : "false");
	if (length < 0 || (size_t)length >= sizeof(body))
		http_send_response(fd, 500, "Internal Server Error", "text/plain", "status failed\n", 14);
	else
		http_send_response(fd, 200, "OK", "application/json", body, (size_t)length);
}

static void send_vmedia_status(int fd)
{
	char body[2048];
	int len = vmedia_format_status_json(body, sizeof(body));
	if (len < 0)
		http_send_response(fd, 500, "Internal Server Error", "text/plain", "status failed\n", 14);
	else
		http_send_response(fd, 200, "OK", "application/json", body, (size_t)len);
}

static void send_vmedia_error(int fd, int status, const char *reason, const char *message)
{
	char body[384];
	char clean[192];
	size_t w = 0;
	int len;
	for (const char *p = message != NULL ? message : "vmedia error"; *p != '\0' && w + 2U < sizeof(clean); ++p) {
		if (*p == '"' || *p == '\\')
			clean[w++] = '\\';
		if ((unsigned char)*p >= 0x20U)
			clean[w++] = *p;
	}
	clean[w] = '\0';
	len = snprintf(body, sizeof(body), "{\"error\":\"%s\"}\n", clean);
	if (len > 0 && (size_t)len < sizeof(body))
		http_send_response(fd, status, reason, "application/json", body, (size_t)len);
	else
		http_send_response(fd, status, reason, "text/plain", "vmedia error\n", 13);
}

static bool route_vmedia(int fd, const char *method, const char *path, char *body, size_t body_length)
{
	if (strcmp(method, "GET") == 0 && strcmp(path, "/vmedia/status") == 0) {
		send_vmedia_status(fd);
		return true;
	}
	if (strcmp(method, "POST") == 0 && strcmp(path, "/vmedia/mount") == 0) {
		char drive_str[16] = {0};
		char source[768] = {0};
		char ro_str[16] = {0};
		char err[192] = {0};
		enum vmedia_drive_id drive;
		bool readonly = true;

		body[body_length] = '\0';
		if (http_parse_form_value(body, "drive", drive_str, sizeof(drive_str)) < 0 ||
		    vmedia_parse_drive(drive_str, &drive) < 0) {
			send_vmedia_error(fd, 400, "Bad Request", "drive must be cd or hd");
			return true;
		}
		if (http_parse_form_value(body, "source", source, sizeof(source)) < 0 || source[0] == '\0') {
			send_vmedia_error(fd, 400, "Bad Request", "source URL or file path required");
			return true;
		}
		if (http_parse_form_value(body, "readonly", ro_str, sizeof(ro_str)) == 0 &&
		    (strcmp(ro_str, "0") == 0 || strcmp(ro_str, "false") == 0))
			readonly = false;
		if (vmedia_mount(drive, source, readonly, err, sizeof(err)) < 0) {
			send_vmedia_error(fd, 502, "Bad Gateway", err[0] != '\0' ? err : "mount failed");
			return true;
		}
		send_vmedia_status(fd);
		return true;
	}
	if (strcmp(method, "POST") == 0 && strcmp(path, "/vmedia/unmount") == 0) {
		char drive_str[16] = {0};
		enum vmedia_drive_id drive;

		body[body_length] = '\0';
		if (http_parse_form_value(body, "drive", drive_str, sizeof(drive_str)) < 0 ||
		    vmedia_parse_drive(drive_str, &drive) < 0) {
			send_vmedia_error(fd, 400, "Bad Request", "drive must be cd or hd");
			return true;
		}
		vmedia_unmount(drive);
		send_vmedia_status(fd);
		return true;
	}
	return false;
}

static void handle_vmedia_upload(int fd, const char *path, const char *initial_body,
	size_t initial_len, size_t content_length)
{
	const char *query = strchr(path, '?');
	char drive_str[16] = {0};
	char name[128] = {0};
	char ro_str[16] = {0};
	char tmp_path[256];
	char err[192] = {0};
	enum vmedia_drive_id drive;
	bool readonly = true;
	int out_fd = -1;
	size_t written = 0;
	uint8_t buf[16384];
	struct timeval upload_timeout = {.tv_sec = 60, .tv_usec = 0};

	if (query == NULL || http_parse_form_value(query + 1, "drive", drive_str, sizeof(drive_str)) < 0 ||
	    vmedia_parse_drive(drive_str, &drive) < 0) {
		send_vmedia_error(fd, 400, "Bad Request", "drive query param must be cd or hd");
		return;
	}
	if (content_length == 0 || content_length > VMEDIA_UPLOAD_MAX_BYTES) {
		send_vmedia_error(fd, 413, "Payload Too Large", "upload must be between 1 byte and 32 MiB");
		return;
	}
	http_parse_form_value(query + 1, "name", name, sizeof(name));
	if (http_parse_form_value(query + 1, "readonly", ro_str, sizeof(ro_str)) == 0 &&
	    (strcmp(ro_str, "0") == 0 || strcmp(ro_str, "false") == 0))
		readonly = false;

	mkdir(VMEDIA_UPLOAD_DIR, 0700);
	snprintf(tmp_path, sizeof(tmp_path), "%s/%s-%ld.img",
		VMEDIA_UPLOAD_DIR, drive == VMEDIA_DRIVE_CD ? "cd" : "hd", (long)fd);
	out_fd = open(tmp_path, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
	if (out_fd < 0) {
		send_vmedia_error(fd, 500, "Internal Server Error", strerror(errno));
		return;
	}
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &upload_timeout, sizeof(upload_timeout));

	if (initial_len > 0) {
		size_t take = initial_len < content_length ? initial_len : content_length;
		if (kvm_write_all_fd(out_fd, initial_body, take) < 0)
			goto io_fail;
		written += take;
	}
	while (written < content_length) {
		size_t want = content_length - written;
		ssize_t n;
		if (want > sizeof(buf))
			want = sizeof(buf);
		n = recv(fd, buf, want, 0);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			goto io_fail;
		if (kvm_write_all_fd(out_fd, buf, (size_t)n) < 0)
			goto io_fail;
		written += (size_t)n;
	}
	close(out_fd);

	if (vmedia_mount_uploaded(drive, tmp_path, name, readonly, err, sizeof(err)) < 0) {
		send_vmedia_error(fd, 502, "Bad Gateway", err[0] != '\0' ? err : "mount failed");
		return;
	}
	send_vmedia_status(fd);
	return;

io_fail:
	if (out_fd >= 0)
		close(out_fd);
	unlink(tmp_path);
	send_vmedia_error(fd, 400, "Bad Request", "upload interrupted or disk full");
}

static void handle_vmedia_ws(int fd, const char *request, const char *path)
{
	const char *query = strchr(path, '?');
	char drive_str[16] = {0};
	char size_str[32] = {0};
	char name[128] = {0};
	char err[192] = {0};
	char *end = NULL;
	unsigned long long size_bytes;
	enum vmedia_drive_id drive;
	int ws_fd;

	if (query == NULL || http_parse_form_value(query + 1, "drive", drive_str, sizeof(drive_str)) < 0 ||
	    vmedia_parse_drive(drive_str, &drive) < 0) {
		send_vmedia_error(fd, 400, "Bad Request", "drive query param must be cd or hd");
		return;
	}
	if (http_parse_form_value(query + 1, "size", size_str, sizeof(size_str)) < 0 ||
	    size_str[0] < '0' || size_str[0] > '9') {
		send_vmedia_error(fd, 400, "Bad Request", "valid positive size query param required");
		return;
	}
	errno = 0;
	size_bytes = strtoull(size_str, &end, 10);
	if (errno != 0 || end == NULL || *end != '\0' || size_bytes == 0 || size_bytes > (1ULL << 48)) {
		send_vmedia_error(fd, 400, "Bad Request", "invalid image size");
		return;
	}
	http_parse_form_value(query + 1, "name", name, sizeof(name));

	if (ws_handshake(fd, request) < 0) {
		http_send_response(fd, 400, "Bad Request", "text/plain", "invalid websocket upgrade\n", 26);
		return;
	}
	ws_fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
	if (ws_fd < 0) {
		struct websocket tmp = {.fd = fd};
		ws_send_close(&tmp, 1011U, "dup failed");
		return;
	}
	if (vmedia_mount_ws(drive, ws_fd, (uint64_t)size_bytes, name, err, sizeof(err)) < 0) {
		kvm_log("vmedia ws mount failed: %s", err[0] != '\0' ? err : "unknown error");
	}
}

static bool route_host(int fd, const char *method, const char *path, const char *body, size_t body_length)
{
	if (strcmp(method, "GET") == 0 && strcmp(path, "/host/status") == 0) {
		bool power_on;
		if (host_ctl_refresh_power_status(&power_on) < 0)
			http_send_response(fd, 503, "Service Unavailable", "application/json",
				"{\"power\":\"unknown\"}\n", 20);
		else if (power_on)
			http_send_response(fd, 200, "OK", "application/json", "{\"power\":\"on\"}\n", 15);
		else
			http_send_response(fd, 200, "OK", "application/json", "{\"power\":\"off\"}\n", 16);
		return true;
	}
	if (strcmp(method, "POST") == 0 && strcmp(path, "/host/power") == 0) {
		const char *action = NULL;
		if (body_length == 2 && memcmp(body, "on", 2) == 0) action = "on";
		if (body_length == 3 && memcmp(body, "off", 3) == 0) action = "off";
		if (body_length == 4 && memcmp(body, "soft", 4) == 0) action = "soft";
		if (body_length == 5 && memcmp(body, "cycle", 5) == 0) action = "cycle";
		if (body_length == 5 && memcmp(body, "reset", 5) == 0) action = "reset";
		if (action == NULL)
			http_send_response(fd, 400, "Bad Request", "text/plain", "invalid power action\n", 21);
		else if (host_ctl_run_power(action, NULL, 0) < 0)
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "power action failed\n", 20);
		else
			http_send_response(fd, 204, "No Content", "text/plain", NULL, 0);
		return true;
	}
	if (strcmp(method, "GET") == 0 && strcmp(path, "/post-codes") == 0) {
		char post_codes[8192];
		if (host_ctl_read_post_codes(post_codes, sizeof(post_codes)) < 0)
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "POST codes unavailable\n", 23);
		else
			http_send_response(fd, 200, "OK", "text/plain; charset=utf-8", post_codes, strlen(post_codes));
		return true;
	}
	return false;
}

static bool route_input(int fd, const char *method, const char *path, char *body, size_t body_length)
{
	if (strcmp(method, "POST") == 0 && strcmp(path, "/input/keyboard") == 0) {
		if (!input_is_enabled())
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "input disabled\n", 15);
		else if (body_length != 8)
			http_send_response(fd, 400, "Bad Request", "text/plain", "expected 8 bytes\n", 17);
		else if (input_send_keyboard((const uint8_t *)body) < 0)
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "input failed\n", 13);
		else
			http_send_response(fd, 204, "No Content", "text/plain", NULL, 0);
		return true;
	}
	if (strcmp(method, "POST") == 0 && strcmp(path, "/input/mouse") == 0) {
		if (!input_is_enabled())
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "input disabled\n", 15);
		else {
			body[body_length] = '\0';
			if (input_handle_mouse_form(body) < 0)
				http_send_response(fd, 400, "Bad Request", "text/plain", "invalid mouse input\n", 20);
			else
				http_send_response(fd, 204, "No Content", "text/plain", NULL, 0);
		}
		return true;
	}
	return false;
}

static void dispatch_request(int fd, const char *request, const char *method,
	const char *path, char *body, size_t body_length)
{
	if (strcmp(method, "GET") == 0 && strcmp(path, "/") == 0) {
		if (web_root_fd >= 0) {
			static const char redirect[] =
				"HTTP/1.1 302 Found\r\nLocation: /novnc/vnc.html?autoconnect=1&path=/websockify&resize=scale\r\n"
				"Content-Length: 0\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
			kvm_send_all(fd, redirect, sizeof(redirect) - 1);
		} else {
			http_send_response(fd, 200, "OK", "text/html; charset=utf-8", index_html, sizeof(index_html) - 1);
		}
		return;
	}
	if (strcmp(method, "GET") == 0 && strcmp(path, "/websockify") == 0) {
		if (ws_handshake(fd, request) < 0)
			http_send_response(fd, 400, "Bad Request", "text/plain", "invalid websocket upgrade\n", 26);
		else
			rfb_session(fd);
		return;
	}
	if (strcmp(method, "GET") == 0 && strncmp(path, "/vmedia/ws", 10) == 0 &&
	    (path[10] == '\0' || path[10] == '?')) {
		handle_vmedia_ws(fd, request, path);
		return;
	}
	if (strcmp(method, "GET") == 0 && web_root_fd >= 0 && strncmp(path, "/novnc/", 7) == 0) {
		serve_web_file(fd, path);
		return;
	}
	if (strcmp(method, "GET") == 0 && strcmp(path, "/kvm/status") == 0) {
		serve_kvm_status(fd);
		return;
	}
	if (strcmp(method, "GET") == 0 && strncmp(path, "/frame.jpg", 10) == 0) {
		struct capture_frame frame;
		if (video_capture_fresh(&frame) < 0)
			http_send_response(fd, 503, "Service Unavailable", "text/plain", "capture unavailable\n", 20);
		else {
			http_send_response(fd, 200, "OK", "image/jpeg", frame.jpeg, frame.jpeg_size);
			video_free_frame(&frame);
		}
		return;
	}
	if (route_host(fd, method, path, body, body_length))
		return;
	if (route_input(fd, method, path, body, body_length))
		return;
	if (route_vmedia(fd, method, path, body, body_length))
		return;
	http_send_response(fd, 404, "Not Found", "text/plain", "not found\n", 10);
}

void http_handle_client(int fd)
{
	char request[HTTP_BUFFER_SIZE + 1];
	char method[8] = {0};
	char path[256] = {0};
	char *header_end = NULL;
	char *body;
	size_t used = 0;
	size_t body_length;
	struct timeval rcv_timeout = {.tv_sec = 5, .tv_usec = 0};
	struct timeval snd_timeout = {.tv_sec = 10, .tv_usec = 0};

	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rcv_timeout, sizeof(rcv_timeout));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &snd_timeout, sizeof(snd_timeout));
	while (used < HTTP_BUFFER_SIZE) {
		ssize_t received = recv(fd, request + used, HTTP_BUFFER_SIZE - used, 0);
		if (received < 0 && errno == EINTR)
			continue;
		if (received <= 0)
			return;
		used += (size_t)received;
		request[used] = '\0';
		header_end = strstr(request, "\r\n\r\n");
		if (header_end != NULL)
			break;
	}
	if (header_end == NULL || memchr(request, '\0', (size_t)(header_end - request)) != NULL ||
	    sscanf(request, "%7s %255s", method, path) != 2) {
		http_send_response(fd, 400, "Bad Request", "text/plain", "bad request\n", 12);
		return;
	}
	if (!http_request_authorized(request)) {
		http_send_unauthorized(fd);
		return;
	}
	body = header_end + 4;
	if (strcmp(method, "POST") == 0 && strncmp(path, "/vmedia/upload", 14) == 0 &&
	    (path[14] == '\0' || path[14] == '?')) {
		if (http_parse_content_length_limit(request, header_end, VMEDIA_UPLOAD_MAX_BYTES, &body_length) < 0) {
			send_vmedia_error(fd, 413, "Payload Too Large", "upload exceeds 32 MiB limit");
			return;
		}
		handle_vmedia_upload(fd, path, body, (size_t)(request + used - body), body_length);
		return;
	}
	if (http_parse_content_length(request, header_end, &body_length) < 0) {
		http_send_response(fd, 400, "Bad Request", "text/plain", "invalid content-length\n", 23);
		return;
	}
	while ((size_t)(request + used - body) < body_length && used < HTTP_BUFFER_SIZE) {
		ssize_t received = recv(fd, request + used, HTTP_BUFFER_SIZE - used, 0);
		if (received < 0 && errno == EINTR)
			continue;
		if (received <= 0)
			return;
		used += (size_t)received;
	}
	if ((size_t)(request + used - body) < body_length) {
		http_send_response(fd, 400, "Bad Request", "text/plain", "short body\n", 11);
		return;
	}
	request[used] = '\0';
	dispatch_request(fd, request, method, path, body, body_length);
}

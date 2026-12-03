#include "socket_management.h"
#include "../communication/socket.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/event.h>
#include "../structure/uthash.h"
#include "../log/log.h"

#define MAX_EVENTS 64


typedef struct {
	soc_client_socket *soc;
	char *module_name;
	char **module_params;
	uint8_t *msg;
	size_t msg_size;
	size_t received;
	UT_hash_handle hh;
} soc_management_socket_entry;

typedef struct {
	uint32_t to_length;
	uint32_t body_size;
	uint32_t status;
	uint8_t uuid[16];
} soc_management_request_header;

struct soc_management_handshake_header {
	uint32_t module_name_length;
};

static int unverified_queue_fd = -1;
static int verified_queue_fd = -1;
// static soc_client_socket *client_socket_tbl[8];
static soc_management_socket_entry *service_map = NULL;


int soc_management_initiate_unverified_socket_queue(){
	if (unverified_queue_fd == -1) {
		unverified_queue_fd = kqueue();
		log_write(LOG_INFO, "unverified kqueue has been created");
	} else log_write(LOG_INFO, "unverified kqueue already exists");
	return unverified_queue_fd;
}


int soc_management_initiate_verified_socket_queue() {
	if (verified_queue_fd == -1) {
		verified_queue_fd = kqueue();
		log_write(LOG_INFO, "verified kqueue has been created");
	} else log_write(LOG_INFO, "verified kqueue already exists");
	return verified_queue_fd;
}


/**
 * @bref
 * helper function to put a socket into kqueue
 *
 * @param *soc socket to put in unverified queue
 * @parma queue_df ~ queue to put the socket into
 *
 * @return
 * 1 if the acion is complete
 * -1 if unverified queue was not initiated
 * -2 if the socket is null
 * -3 if the fail to get socket_df
 * -4 if fail to push the socket into queue
 */
static int soc_management_register_watch_socket(const soc_client_socket *soc, int queue_fd){
	if (queue_fd == -1) return -1;
	if (soc == NULL) return -2;

	int soc_fd = soc_get_client_fd(soc);
	if (soc_fd < 0) return -3;

	struct kevent change_event;
	EV_SET(&change_event, soc_fd, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, (void *)soc);
	int push_status = kevent(queue_fd, &change_event, 1, NULL, 0, NULL);
	if (push_status < 0) return -4;
	return 1;
}


/**
 * @brief
 * helper function to remove a socket from kqueue
 *
 * @param *soc ~ socket to put into queue
 * @param queue ~ queue to remove socket from
 *
 * @return 1 ~ if nothing wrong
 * -1 ~ params check fail
 * -2 ~ fail to get client socket
 * -3 ~ fail to remove socket from queue
 */
static int soc_management_withdraw_watch_socket(const soc_client_socket *soc, int queue_df){
	if (queue_df == -1 || soc == NULL) return -1;

	int soc_fd = soc_get_client_fd(soc);
	if (soc_fd < 0) return -2;

	struct kevent delete_event;
	EV_SET(&delete_event, soc_fd, EVFILT_READ, EV_DELETE, 0, 0, (void *)soc);
	int delete_status = kevent(queue_df, &delete_event, 1, NULL, 0, NULL);
	if (delete_status < 0) return -3;

	return 1;
}


void *soc_management_handshake(void *arg){
	// ----- check verified and unverified queue is intialized -----
	if (unverified_queue_fd == -1 || verified_queue_fd == -1) {
		return NULL;
	}

	// ----- convert to int -----
	int amount_timeout = *((int *) arg); // convert to integer

	struct kevent active_events[MAX_EVENTS]; // array to hold the viable sockets

	struct timespec timeout; // set timeout
	timeout.tv_sec = amount_timeout; // seconds
	timeout.tv_nsec = 0; // nanoseconds

	log_write(LOG_INFO, "Orchestrator - handshake is up and running");
	while(1){
		int ready_count = kevent(unverified_queue_fd, NULL, 0, active_events, MAX_EVENTS, &timeout); // wait for maximum `timeout`, then get a list of sockets that have message ready

		for (int i = 0; i < ready_count; i++) { // itereate through ready sockets
			soc_client_socket *soc = (soc_client_socket *) active_events[i].udata; // ready socket

			if (soc == NULL) continue; // defends against ghost pointer

			if (active_events[i].flags & EV_EOF) { // check if the socket is closed
				soc_client_socket_free(soc);
				soc_management_withdraw_watch_socket(soc, unverified_queue_fd);
				continue;
			}

			// ----- Handshake -----
			// todo: non-block read from socket
			// ----- receive module name lenght from socket -----
			// ----- receive 32 bits (4 bytes integer) from socket -----
			soc_management_handshake_header handshake_header;
			soc_read(soc, &handshake_header, sizeof(handshake_header));
			// todo: check if the reading is success
			// ----- convert to litte edian -----
			handshake_header.module_name_length = ntohl(handshake_header.module_name_length);
			// ----- log the information -----
			int module_name_length = (int) handshake_header.module_name_length;
			// todo: check the size of the module_name_length and module_param_length
			char module_name_length_str[65];
			snprintf(module_name_length_str, sizeof(module_name_length_str), "Orchestrator - handshake - socket said its names is %d char long", module_name_length);
			log_write(LOG_INFO, module_name_length_str);

			// ----- receive actual module name -----
			char module_name[handshake_header.module_name_length + 1];
			soc_read(soc, module_name, handshake_header.module_name_length);
			// todo: check if the reading is success
			module_name[handshake_header.module_name_length] = '\0';
			// ----- log the information -----
			char msg[29 + strlen(module_name)];
			msg[0] = '\0';
			strcat(msg, "client said module_name is: ");
			strcat(msg, module_name);
			log_write(LOG_INFO, msg);

			// ----- put the socket into lookup map -----
			soc_management_socket_entry *entry = malloc(sizeof(soc_management_socket_entry));
			entry -> module_name = malloc(strlen(module_name) + 1);
			strcpy(entry->module_name, module_name);
			entry -> module_name[strlen(module_name)] = '\0';
			entry -> soc = soc;
			HASH_ADD_STR(service_map, module_name, entry);

			// ----- remove the socket from unverified queue -----
			soc_management_register_watch_socket(soc, verified_queue_fd);

			// ----- add the socket into verified queue -----
			soc_management_withdraw_watch_socket(soc, unverified_queue_fd);
		}
	}
	return NULL;
}


void *soc_management_request_handler(void* arg) {
	if (verified_queue_fd == -1) return NULL;

	struct kevent active_events[MAX_EVENTS];

	while(1) {
		int ready_count = kevent(verified_queue_fd, NULL, 0, active_events, MAX_EVENTS, NULL);

		for (int i = 0; i < ready_count; i++) {
			// ----- get data from kqueue -----
			soc_client_socket *soc = (soc_client_socket *) active_events[i].udata;

			// ----- read request header -----
			soc_management_request_header header;
			soc_read(soc, &header, sizeof(header));
			// ----- convert from big-edian to little-edian
			header.body_size = ntohl(header.body_size);
			header.to_length = ntohl(header.to_length);
			header.status = ntohl(header.status);
			// ----- log the answer -----
			char buffer[120];
			sprintf(buffer, "module said: to_module_name_length = %d, msg_body_size = %d, staus = %d, UUID = %s", header.to_length, header.body_size, header.status, header.uuid);
			log_write(LOG_INFO, buffer);

			// ----- read to module name -----
			char to_module_name[header.to_length + 1];
			soc_read(soc, &to_module_name, header.to_length);
			to_module_name[header.to_length] = '\0';
			sprintf(buffer, "module said: the following msg to module '%s'", to_module_name);
			log_write(LOG_INFO, buffer);

			// ----- read body -----
			char body[header.body_size + 1];
			soc_read(soc, &body, header.body_size);
			body[header.body_size] = '\0';
			sprintf(buffer, "module said: the body msg is '%s'", body);
			log_write(LOG_INFO, buffer);

			soc_management_socket_entry *entry;

			HASH_FIND_STR(service_map, to_module_name, entry);
			// todo: handle when no socket found
			printf("retreated socket\n");
			soc_write(entry->soc, &header.body_size, sizeof(header.body_size));
			soc_write(entry->soc, body, header.body_size);
		}
	}
	return NULL;
}

void *soc_management_acceptor(void *arg){
	if (arg == NULL || unverified_queue_fd == -1) {
		log_write(4, "Acceptor - unverified queue was not intialized or server socker file descriptor was NULL");
		return NULL;
	}

	soc_server_socket *server_soc = (soc_server_socket *) arg;
	soc_client_socket *client_soc = NULL;
	int status = 0;

	log_write(LOG_INFO, "Orchestrator - acceptor is up and running");

	while (1){
		status = soc_create_accept_client(server_soc, &client_soc);
		if (status == 1){
			int push_status = soc_management_register_watch_socket(client_soc, unverified_queue_fd); // register the newly accepted socket with unverified queue
			if (push_status < 0) {
				printf("WARNING: unverified queue full or error, drop the socket");
				soc_client_socket_free(client_soc);
			}
			log_write(LOG_INFO, "Acceptor - accepted a socket");
		} else if (status == -1) {
			log_write(LOG_FATAL, "Acceptor - incorrect params");
			break;
		} else if (status == -2) {
			log_write(LOG_ERROR, "Acceptor - fail to create client socket FD");
			continue;
		} else if (status == -3) {
			log_write(LOG_FATAL, "Acceptor - fail to malloc soc_client_socket");
			break;
		}
	}
	return NULL;
}

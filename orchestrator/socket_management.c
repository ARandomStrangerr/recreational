#include "socket_management.h"
#include "../communication/socket.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include "../structure/uthash.h"
#include "../log/log.h"

#define MAX_EVENTS 64


typedef struct {
	soc_client_socket *soc;
	char *module_name;
	uint8_t *msg;
	int local_port;
	char peer_addr[64];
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
static int soc_management_register_watch_socket(const soc_management_socket_entry *socket_entry, int queue_fd){
	if (queue_fd == -1) return -1;
	if (socket_entry == NULL) return -2;

	int soc_fd = soc_get_client_fd(socket_entry -> soc);
	if (soc_fd < 0) return -3;

	struct kevent change_event;
	EV_SET(&change_event, soc_fd, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, (void *)socket_entry);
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
static int soc_management_withdraw_watch_socket(const soc_management_socket_entry *socket_entry, int queue_df){
	if (queue_df == -1 || socket_entry == NULL) return -1;

	int soc_fd = soc_get_client_fd(socket_entry->soc);
	if (soc_fd < 0) return -2;

	struct kevent delete_event;
	EV_SET(&delete_event, soc_fd, EVFILT_READ, EV_DELETE, 0, 0, (void *)socket_entry);
	int delete_status = kevent(queue_df, &delete_event, 1, NULL, 0, NULL);
	if (delete_status < 0) return -3;

	return 1;
}


void *soc_management_handshake(void *arg){
	// ----- log msg buffer -----
	char log_msg_buffer[256];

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
			soc_management_socket_entry *ready_entry = (soc_management_socket_entry *) active_events[i].udata; // ready entries
			soc_client_socket *soc = ready_entry -> soc;

			if (soc == NULL) continue; // defends against ghost pointer

			if (active_events[i].flags & EV_EOF) { // check if the socket is closed
				soc_client_socket_free(soc);
				soc_management_withdraw_watch_socket(ready_entry, unverified_queue_fd);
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
			snprintf(log_msg_buffer, sizeof(log_msg_buffer), "Orchestrator - handshake - socket at port %d | module_name_length = %d", ready_entry->local_port, module_name_length);
			log_write(LOG_INFO, log_msg_buffer);

			// ----- receive actual module name -----
			ready_entry -> module_name = malloc(handshake_header.module_name_length + 1);
			soc_read(soc, ready_entry -> module_name, handshake_header.module_name_length);
			// todo: check if the reading is success
			ready_entry -> module_name[handshake_header.module_name_length] = '\0';
			// ----- log the information -----
			sprintf(log_msg_buffer, "Orchestrator - handshake - socket at port %d | module_name = %s", ready_entry->local_port, ready_entry -> module_name);
			log_write(LOG_INFO, log_msg_buffer);

			// ----- put the socket into lookup map -----
			HASH_ADD_STR(service_map, module_name, ready_entry);
			sprintf(log_msg_buffer, "Orchestrator - handshake - %s | added to lookup map", ready_entry -> module_name);
			log_write(LOG_INFO, log_msg_buffer);

			// ----- remove the socket from unverified queue -----
			soc_management_register_watch_socket(ready_entry, verified_queue_fd);
			sprintf(log_msg_buffer, "Orchestrator - handshake - %s | add to verified kqueue", ready_entry -> module_name);
			log_write(LOG_INFO, log_msg_buffer);

			// ----- add the socket into verified queue -----
			soc_management_withdraw_watch_socket(ready_entry, unverified_queue_fd);
			sprintf(log_msg_buffer, "Orchestrator - handshake - %s | remove from unverified kqueue", ready_entry -> module_name);
			log_write(LOG_INFO, log_msg_buffer);
		}
	}
	return NULL;
}


void *soc_management_request_handler(void* arg) {
	// ----- msg log buffer declare -----
	char log_msg_buffer[256];

	if (verified_queue_fd == -1) return NULL;

	struct kevent active_events[MAX_EVENTS];

	while(1) {
		int ready_count = kevent(verified_queue_fd, NULL, 0, active_events, MAX_EVENTS, NULL);

		for (int i = 0; i < ready_count; i++) {
			// ----- get data from kqueue -----
			soc_management_socket_entry *from_entry = (soc_management_socket_entry *) active_events[i].udata;
			soc_client_socket *soc = from_entry -> soc;

			// ----- read request header -----
			soc_management_request_header header;
			soc_read(soc, &header, sizeof(header));
			// ----- convert from big-edian to little-edian
			header.body_size = ntohl(header.body_size);
			header.to_length = ntohl(header.to_length);
			header.status = ntohl(header.status);
			// ----- log the answer -----
			sprintf(log_msg_buffer, "Orchestrator - request handler - %s | uuid = %s | status = %d | to_module_name_length = %d | body_length = %d", from_entry ->  module_name, header.uuid , header.status, header.to_length, header.body_size);
			log_write(LOG_INFO, log_msg_buffer);

			// ----- read to module name -----
			char to_module_name[header.to_length + 1];
			soc_read(soc, &to_module_name, header.to_length);
			to_module_name[header.to_length] = '\0';
			sprintf(log_msg_buffer, "Orchestrator - request handler - %s - uuid = %s | to_name = %s", from_entry->module_name, header.uuid, to_module_name);
			log_write(LOG_INFO, log_msg_buffer);

			// ----- read body -----
			char body[header.body_size + 1];
			soc_read(soc, &body, header.body_size);
			body[header.body_size] = '\0';
			sprintf(log_msg_buffer, "Orchestrator - request handler - %s - uuid = %s | body =`%s`", from_entry->module_name, header.uuid, body);
			log_write(LOG_INFO, log_msg_buffer);

			soc_management_socket_entry *to_entry;

			HASH_FIND_STR(service_map, to_module_name, to_entry);
			// todo: handle when no socket found
			printf("retreated socket\n");
			soc_write(to_entry->soc, &header.body_size, sizeof(header.body_size));
			soc_write(to_entry->soc, body, header.body_size);
		}
	}
	return NULL;
}


void *soc_management_acceptor(void *arg){
	char buffer[131];

	// ----- check for params -----
	if (arg == NULL || unverified_queue_fd == -1) {
		log_write(4, "Orchestrator - Acceptor - unverified queue was not intialized or server socker file descriptor was NULL");
		return NULL;
	}

	soc_server_socket *server_soc = (soc_server_socket *) arg;
	soc_client_socket *client_soc = NULL;
	int status = 0;

	log_write(LOG_INFO, "Orchestrator - Acceptor - up and running");

	while (1){
		status = soc_create_accept_client(server_soc, &client_soc);
		if (status == 1){
			// ----- accept an incoming socket -----
			// ----- prepare an entry to put int map -----
			soc_management_socket_entry *entry = malloc(sizeof(soc_management_socket_entry));
			entry -> soc = client_soc;
			soc_get_connection_info(client_soc, entry->peer_addr, &(entry->local_port));
			// ----- register socket with unverified queue -----
			int push_status = soc_management_register_watch_socket(entry, unverified_queue_fd);
			if (push_status < 0) {
				printf("WARNING: unverified queue full or error, drop the socket");
				soc_client_socket_free(client_soc);
			}
			sprintf(buffer, "Orchestrator - Acceptor - socket %s on %d | accepted", entry -> peer_addr, entry -> local_port);
			log_write(LOG_INFO, buffer);

			// ----- convert socket into non-block -----
			soc_set_socket_nonblocking(client_soc);
			sprintf(buffer, "Orchestrator - Acceptor - socket %s on %d | converted to non-block", entry -> peer_addr, entry -> local_port);
			log_write(LOG_INFO, buffer);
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

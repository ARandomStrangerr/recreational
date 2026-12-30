#include "socket_management.h"
#include "../communication/socket.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <unistd.h>
#include <uuid/uuid.h>
#include "../structure/uthash.h"
#include "../log/log.h"

#define MAX_EVENTS 64

typedef enum {
	SOC_MANAGEMENT_SOC_READ_CYCLE_MODULE_NAME_LENGTH,
	SOC_MANAGEMENT_SOC_READ_CYCLE_MODULE_NAME,
	SOC_MANAGEMENT_SOC_READ_CYCLE_HEADER,
	SOC_MANAGEMENT_SOC_READ_CYCLE_TO_MODULE_NAME,
	SOC_MANAGEMENT_SOC_READ_CYCLE_BODY
} SOC_MANAGEMENT_SOCKET_STAGE;

typedef struct {
	uint32_t to_length;
	uint32_t body_size;
	uint32_t status;
	uint8_t uuid[36];
} soc_management_request_header;

typedef struct {
	soc_client_socket *soc;
	size_t module_name_length;
	char *module_name;
	char *to_module_name;
	uint8_t *msg;
	int local_port;
	char peer_addr[64];
	size_t msg_size;
	size_t received;
	UT_hash_handle hh;
	SOC_MANAGEMENT_SOCKET_STAGE stage;
	soc_management_request_header header;
} soc_management_socket_entry;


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
 * @brief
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

	log_write(LOG_INFO, "Orchestrator - Handshake | up and running");
	while(1){
		/** ----- get the ready sockets -----
		 * those are socket will be ready to read
		 * either socket has viable byte to read
		 * or socket is dormant after 1 sec
		 */
		int ready_count = kevent(unverified_queue_fd, NULL, 0, active_events, MAX_EVENTS, &timeout);

		// ----- loop iterate through ready sockets -----
		for (int i = 0 ; i < ready_count; i++) {
			// ----- grab the instance of ready entry -----
			soc_management_socket_entry *ready_entry = (soc_management_socket_entry *) active_events[i].udata;
			soc_client_socket *soc = ready_entry -> soc;

			// todo: check ghost pointer
			// todo: check socket is closed

			// ----- read differently based on the stage of the socket -----
			int stt = 0;
			switch (ready_entry->stage) {
				// ----- case reading module name length -----
				case SOC_MANAGEMENT_SOC_READ_CYCLE_MODULE_NAME_LENGTH:
					stt = soc_read_nonblock(soc, &ready_entry->module_name_length, ready_entry->msg_size, &(ready_entry->received));
					switch (stt) {
						// ----- finished reading -----
						case 1:
							ready_entry->module_name_length = ntohl(ready_entry->module_name_length);
							ready_entry->module_name = malloc(ready_entry->module_name_length + 1);
							ready_entry->received = 0;
							ready_entry->stage = SOC_MANAGEMENT_SOC_READ_CYCLE_MODULE_NAME;
							sprintf(log_msg_buffer, "Orchestrator - Handshake - socket %s on %d | received name length = %d", ready_entry->peer_addr, ready_entry->local_port, (int) ready_entry->module_name_length);
							log_write(LOG_INFO, log_msg_buffer);
							break;
						// ----- partially read -----
						case 2:
							sprintf(log_msg_buffer, "Orchestrator - Handshake - socket %s on %d | Partially received module name length", ready_entry->peer_addr, ready_entry->local_port);
							log_write(LOG_WARN, log_msg_buffer);
							break;
						// ----- incorrect params -----
						case -1:
							sprintf(log_msg_buffer, "Orchestrator - Handshake - socket %s on %d | For some reason I wrote this code and somehow passed the wrong params 1", ready_entry ->peer_addr, ready_entry->local_port);
							log_write(LOG_FATAL, log_msg_buffer);
							exit(-1);
							break;
						// ----- peer closed -----
						case -2:
							sprintf(log_msg_buffer, "Orchestrator - Handshake - socket %s on %d | Client socket has been closed when reading module name length", ready_entry->peer_addr, ready_entry->local_port);
							log_write(LOG_ERROR, log_msg_buffer);
							soc_client_socket_free(ready_entry->soc);
							soc_management_withdraw_watch_socket(ready_entry, unverified_queue_fd);
							free(ready_entry);
							break;
						default:
							break;
					}
					break;
				// ----- reading module name -----
				case SOC_MANAGEMENT_SOC_READ_CYCLE_MODULE_NAME:
					stt = soc_read_nonblock(soc, ready_entry->module_name, ready_entry->module_name_length, &(ready_entry->received));
					// finishd read module name
					switch (stt) {
						// ----- received the complete message -----
						case 1:
							ready_entry->module_name[ready_entry->module_name_length] = '\0';
							ready_entry->received = 0;
							ready_entry->msg_size = sizeof(soc_management_request_header);
							ready_entry->stage = SOC_MANAGEMENT_SOC_READ_CYCLE_HEADER;
							soc_management_withdraw_watch_socket(ready_entry, unverified_queue_fd);
							soc_management_register_watch_socket(ready_entry, verified_queue_fd);
							HASH_ADD_STR(service_map, module_name, ready_entry);
							sprintf(log_msg_buffer, "Orchestrator - Handshake - socket %s on %d | name now is: %s", ready_entry->peer_addr, ready_entry->local_port, ready_entry->module_name);
							log_write(LOG_INFO, log_msg_buffer);
							break;
						// ----- partially received message -----
						case 2:
							sprintf(log_msg_buffer, "Orchestrator - Handshake - socket %s on %d | Partially received module name", ready_entry->peer_addr, ready_entry->local_port);
							log_write(LOG_WARN, log_msg_buffer);
							break;
						// ------
						case -1:
							sprintf(log_msg_buffer, "Orchestrator - Handshake - socket %s on %d | For some reason I wrote this code and somehow passed the wrong params 2", ready_entry ->peer_addr, ready_entry->local_port);
							log_write(LOG_FATAL, log_msg_buffer);
							exit(-1);
						case -2:
							sprintf(log_msg_buffer, "Orchestrator - Handshake - socket %s on %d | Client socket has been closed when reading module name", ready_entry->peer_addr, ready_entry->local_port);
							log_write(LOG_ERROR, log_msg_buffer);
							soc_client_socket_free(ready_entry->soc);
							free(ready_entry->module_name);
							soc_management_withdraw_watch_socket(ready_entry, unverified_queue_fd);
							free(ready_entry);
							// free()
						default:
							break;
					}
					break;
				// ----- case that the stage is incorrect -----
				default:
					break;
			}
		}
	}
	return NULL;
}


void *soc_management_request_handler() {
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
			int stt = -3;

			switch (from_entry->stage) {
				// ----- read header -----
				case SOC_MANAGEMENT_SOC_READ_CYCLE_HEADER:
					stt = soc_read_nonblock(soc, &from_entry->header, from_entry->msg_size, &from_entry->received);
					switch (stt) {
						case 1:
							from_entry->header.body_size = ntohl(from_entry->header.body_size);
							from_entry->header.to_length = ntohl(from_entry->header.to_length);
							from_entry->header.status = ntohl(from_entry->header.status);
							from_entry->stage = SOC_MANAGEMENT_SOC_READ_CYCLE_BODY;
							from_entry->to_module_name = malloc(from_entry->header.to_length + 1);
							from_entry->msg = malloc(from_entry->header.body_size + 1);
							if (strncmp(from_entry->header.uuid, "000000000000000000000000000000000000", 36) == 0){
								uuid_t bin;
								char uuid_generated[37];
								uuid_generate(bin);
								uuid_unparse_lower(bin, uuid_generated);
								memcpy(from_entry->header.uuid, uuid_generated, 36);
								soc_write(from_entry->soc, from_entry->header.uuid, 36);
							}
							from_entry->received = 0;
							sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | uuid = %s | status = %d | to_module_name_length = %d | body_length = %d", from_entry ->  module_name, from_entry->header.uuid , from_entry->header.status, from_entry->header.to_length, from_entry->header.body_size);
							log_write(LOG_INFO, log_msg_buffer);
							break;
						case 2:
							sprintf(log_msg_buffer, "Orchestrator - Request Handleer - %s | Partially received header", from_entry->module_name);
							log_write(LOG_WARN, log_msg_buffer);
							break;
						case -1:
							sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | For some reason I wrote this code and somehow passed the wrong params 2", from_entry->module_name);
							log_write(LOG_FATAL, log_msg_buffer);
							exit(-1);
						case -2:
							sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | Client socket has been closed when reading header", from_entry->module_name);
							log_write(LOG_ERROR, log_msg_buffer);
							soc_management_withdraw_watch_socket(from_entry, verified_queue_fd);
							free(from_entry->module_name);
							soc_client_socket_free(from_entry->soc);
							HASH_DEL(service_map, from_entry);
							free(from_entry);
							break;
						default:
							break;
					}
					break;
				// ----- read body -----
				case SOC_MANAGEMENT_SOC_READ_CYCLE_BODY:
					stt = soc_read_nonblock(soc, from_entry->msg, from_entry->header.body_size, &from_entry->received);
					switch (stt) {
						case 1:
							printf("HELLO`");
							from_entry->msg[from_entry->header.body_size] = '\0';
							from_entry->stage = SOC_MANAGEMENT_SOC_READ_CYCLE_TO_MODULE_NAME;
							from_entry->received = 0;
							sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | body = %s", from_entry->header.uuid, from_entry->msg);
							log_write(LOG_INFO, log_msg_buffer);
							break;
						case 2:
							sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | Partially received body", from_entry->header.uuid);
							log_write(LOG_WARN, log_msg_buffer);
							break;
						case -1:
							sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | For some reason I wrote this code and somehow passed the wrong params 3", from_entry->module_name);
							log_write(LOG_FATAL, log_msg_buffer);
							exit(-1);
							break;
						case -2:
							sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | Client socket has been closed when reading body", from_entry->header.uuid);
							log_write(LOG_ERROR, log_msg_buffer);
							HASH_DEL(service_map, from_entry);
							soc_management_withdraw_watch_socket(from_entry, verified_queue_fd);
							soc_client_socket_free(from_entry->soc);
							free(from_entry->msg);
							free(from_entry->module_name);
							free(from_entry);
							break;
						default:
							break;
					}
					break;
				// ----- read to module name -----
				case SOC_MANAGEMENT_SOC_READ_CYCLE_TO_MODULE_NAME:
					stt = soc_read_nonblock(soc, from_entry->to_module_name, from_entry->header.to_length, &from_entry->received);
					switch (stt) {
						case 1:
							from_entry->to_module_name[from_entry->header.to_length] = '\0';
							from_entry->stage = SOC_MANAGEMENT_SOC_READ_CYCLE_HEADER;
							from_entry->received = 0;
							sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | to = %s", from_entry->header.uuid, from_entry->to_module_name);
							log_write(LOG_INFO, log_msg_buffer);

							soc_management_socket_entry *to_entry = NULL;
							HASH_FIND_STR(service_map, from_entry->to_module_name, to_entry);
							if (to_entry == NULL) {
								sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | No to module name = %s", from_entry->header.uuid, from_entry->to_module_name);
								log_write(LOG_ERROR, log_msg_buffer);
							}
							else {
								soc_write(to_entry->soc, from_entry->msg, from_entry->header.body_size);
								sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | body is sent", from_entry->header.uuid);
								log_write(LOG_INFO, log_msg_buffer);
							}
							break;
						case 2:
							sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | Partially received to module name", from_entry->header.uuid);
							log_write(LOG_WARN, log_msg_buffer);
							break;
						case -1:
							sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | For some reason I wrote this code and somehow passed the wrong params 4", from_entry->module_name);
							log_write(LOG_FATAL, log_msg_buffer);
							exit(-1);
							break;
						case -2:
							sprintf(log_msg_buffer, "Orchestrator - Request Handler - %s | Client socket has been closed when reading to module name", from_entry->header.uuid);
							log_write(LOG_ERROR, log_msg_buffer);
							HASH_DEL(service_map, from_entry);
							soc_management_withdraw_watch_socket(from_entry, verified_queue_fd);
							soc_client_socket_free(from_entry->soc);
							free(from_entry->msg);
							free(from_entry->module_name);
							free(from_entry);
							break;
						default:
							break;
					}
					break;
				default:
					break;
			}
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
			entry->soc = client_soc;
			entry->stage = SOC_MANAGEMENT_SOC_READ_CYCLE_MODULE_NAME_LENGTH;
			entry->msg_size = sizeof(uint32_t); // data size of the first step is 4 bytes integer
			entry->received = 0;
			soc_get_connection_info(client_soc, entry->peer_addr, &(entry->local_port));
			sprintf(buffer, "Orchestrator - Acceptor - socket %s on %d | accepted", entry -> peer_addr, entry -> local_port);
			log_write(LOG_INFO, buffer);
			// ----- convert socket into non-block -----
			soc_set_socket_nonblocking(client_soc);
			sprintf(buffer, "Orchestrator - Acceptor - socket %s on %d | converted to non-block", entry -> peer_addr, entry -> local_port);
			log_write(LOG_INFO, buffer);
			// ----- register socket with unverified queue -----
			int push_status = soc_management_register_watch_socket(entry, unverified_queue_fd);
			if (push_status < 0) {
				printf("WARNING: unverified queue full or error, drop the socket");
				soc_client_socket_free(client_soc);
			}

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

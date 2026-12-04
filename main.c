#include "communication/socket.h"
#include "orchestrator/socket_management.h"
#include "log/log.h"
#include "pthread.h"
#include <stdio.h>
#include <string.h>

int main() {
	// ----- initiate log consumer thread -----
	pthread_t log_consumer_thread;
	pthread_create(&log_consumer_thread, NULL, log_read, NULL);
	log_write(1, "started thread for log");

	// ----- initiate server socket -----
	soc_server_socket *server_soc;
	soc_create_server_socket(&server_soc, SOC_TCP, SOC_IPV4, 8080);
	log_write(1, "started socket and bind socket to port 8080");

	// ----- let the server socet listen -----
	soc_start_listen(server_soc, 10);
	log_write(1, "socket start to listen");

	// ----- initiate kqueue for verified and unverified sockets -----
	soc_management_initiate_unverified_socket_queue();
	soc_management_initiate_verified_socket_queue();

	// ----- initiate thread for acceptor -----
	pthread_t acceptor_thread;
	pthread_create(&acceptor_thread, NULL, soc_management_acceptor, server_soc);

	// ----- initiate thread for handshake -----
	pthread_t handshake_thread;
	int timeout = 5;
	pthread_create(&handshake_thread, NULL, soc_management_handshake, &timeout);
//
// 	// ----- initiate thread for request handler -----
// 	pthread_t handler_thread;
// 	pthread_create(&handler_thread, NULL, soc_management_request_handler, NULL);

	// -----join threads -----
	pthread_join(log_consumer_thread, NULL);
	pthread_join(acceptor_thread, NULL);
	pthread_join(handshake_thread, NULL);
	// pthread_join(handler_thread, NULL);
}

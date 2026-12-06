#include "socket.h"
#include <cerrno>
#include <stdint.h>
#include <sys/socket.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <errno.h>


struct soc_server_socket {
	int socket_fd;
	int port;
	SOC_PROTOCOL_FAMILY protocol_type;
	SOC_ADDRESS_FAMILY address_type;
	int max_queue;
};


struct soc_client_socket {
	int socket_df;
	SOC_ADDRESS_FAMILY address_type;
	int non_block_status;
};


int soc_create_server_socket(soc_server_socket **server_soc, SOC_PROTOCOL_FAMILY protocol_type, SOC_ADDRESS_FAMILY address_type, int port){
	// ----- check params -----
	if (server_soc == NULL) return -1;

	int sys_protocol_type;
	int sys_family_type;

	switch (protocol_type) {
		case SOC_TCP:
			sys_protocol_type = SOCK_STREAM;
			break;
		case SOC_UDP:
			sys_protocol_type = SOCK_DGRAM;
			break;
		default:
			return -1;
	}

	switch (address_type) {
		case SOC_IPV4:
			sys_family_type = AF_INET;
			break;
		case SOC_IPV6:
			sys_family_type = AF_INET6;
			break;
		default:
			// not supported yet
			return -2;
	}

	// 1. create socket - the receptionist
	int socket_df = socket(sys_family_type, sys_protocol_type, 0);
	if (socket_df < 0){
		return  -3;
	}

	// 2. bind the above socket to a port - give a position where receptionist greet incoming people
	struct sockaddr *addr = NULL;
	struct sockaddr_in server_addr;
	struct sockaddr_in6 server_addr6;
	socklen_t addr_len = 0;
	switch (address_type) {
		case SOC_IPV4:
			memset(&server_addr, 0, sizeof(server_addr));
			server_addr.sin_family = sys_family_type;
			server_addr.sin_port = htons(port);
			server_addr.sin_addr.s_addr = htonl(INADDR_ANY);
			addr = (struct sockaddr*) &server_addr;
			addr_len = sizeof(server_addr);
			break;
		case SOC_IPV6:
			memset(&server_addr6, 0, sizeof(server_addr6));
			server_addr6.sin6_family = sys_family_type;
			server_addr6.sin6_port = htons(port);
			server_addr6.sin6_addr = in6addr_any;
			addr = (struct sockaddr*) &server_addr6;
			addr_len = sizeof(server_addr6);
			break;
		default:
			// not supported yet
			close(socket_df);
			return -1;
	}

	int bind_result = bind(socket_df, addr, addr_len);
	if (bind_result < 0) {
	    close(socket_df);
		return -5;
	}

	*server_soc = malloc(sizeof(soc_server_socket));
	if (server_soc == NULL) {
		close(socket_df);
		return -6;
	}
	(*server_soc) -> socket_fd = socket_df;
	(*server_soc) -> port = port;
	(*server_soc) -> protocol_type = protocol_type;
	(*server_soc) -> address_type = address_type;
	(*server_soc) -> max_queue = -1;
	return 1;
}


int soc_start_listen(soc_server_socket *soc, int max_queue){
	if (soc == NULL || soc -> protocol_type != SOC_TCP){
		return -1;
	}

	int listen_status = listen(soc -> socket_fd, max_queue);
	if (listen_status < 0){
		return -1;
	}
	soc -> max_queue = max_queue;
	return listen_status;
}


int soc_create_accept_client(soc_server_socket *server_soc, soc_client_socket **client_soc){
	if (server_soc == NULL || server_soc -> protocol_type != SOC_TCP){
		return -1;
	}

	struct sockaddr_storage client_addr;
	memset(&client_addr, 0, sizeof(client_addr));
	socklen_t soc_len = sizeof(client_addr);
	int soc_df = accept(server_soc -> socket_fd, (struct sockaddr*) &client_addr, &soc_len);
	if (soc_df < 0){
		return -2;
	}

	*client_soc = malloc(sizeof(soc_client_socket));
	if (*client_soc == NULL) {
		close(soc_df);
		return -3;
	}
	(*client_soc) -> socket_df = soc_df;
	(*client_soc) -> address_type = server_soc -> address_type;
	return 1;
}

int soc_write(const soc_client_socket *soc, const void* data, size_t data_len) {
	if (soc == NULL || data == NULL || data_len == 0){
		return -1;
	}

	const uint8_t *byte_ptr = (const uint8_t *) data;
	size_t sent_bytes = 0;

	while (sent_bytes < data_len){
		ssize_t res = write(soc -> socket_df, byte_ptr + sent_bytes, data_len - sent_bytes);
		if (res <= 0 ) {
			return -1;
		}
		sent_bytes += res;
	}

	return 1;
}

int soc_read(const soc_client_socket *soc, void *buffer, const size_t data_len) {
	if (soc == NULL || buffer == NULL || data_len == 0) {
		return -1;
	}
	uint8_t *buffer_byte_ptr = (uint8_t *) buffer;
	size_t read_bytes = 0;

	while (read_bytes < data_len){
		ssize_t res = read (soc -> socket_df, buffer_byte_ptr + read_bytes, data_len - read_bytes);
		if (res <= 0){
			return -2;
		}
		read_bytes += res;
	}

	return 1;
}

void soc_client_socket_free(soc_client_socket *client_soc) {
	if (client_soc == NULL) return;
	close(client_soc -> socket_df);
	free(client_soc);
	return;
}

void soc_server_socket_free(soc_server_socket *server_soc) {
	if (server_soc == NULL) return;
	close(server_soc -> socket_fd);
	free(server_soc);
	return;
}

int soc_get_client_fd(const soc_client_socket *soc) {
	if (soc == NULL) return -1;
	return soc->socket_df;
}

int soc_create_connect_client_socket(soc_client_socket **soc, SOC_PROTOCOL_FAMILY soc_protocol, SOC_ADDRESS_FAMILY soc_addr, const char *ip_addr, int port){
	if (soc == NULL || ip_addr == NULL || port == 0) return -1;

	int sys_protocol_type;
	switch (soc_protocol) {
		case SOC_TCP:
			sys_protocol_type = SOCK_STREAM;
			break;
		case SOC_UDP:
			sys_protocol_type = SOCK_DGRAM;
			break;
		default:
			return -1;
	}

	int sys_family_type;
	switch (soc_addr) {
		case (SOC_IPV4):
			sys_family_type = AF_INET;
			break;
		case (SOC_IPV6):
			sys_family_type = AF_INET6;
			break;
		case (SOC_LOCAL_HOST):
			sys_family_type = AF_INET;
			ip_addr = "127.0.0.1";
			break;
		default:
			return -1;
	}

	int soc_df = socket(sys_family_type, sys_protocol_type, 0);
	if (soc_df < 0) return -2;

	struct sockaddr *addr = NULL;
	struct sockaddr_in server_addr;
	struct sockaddr_in6 server_addr6;
	socklen_t addr_len = 0;
	switch (sys_family_type) {
		case (AF_INET): {
			memset(&server_addr, 0, sizeof(server_addr));
			server_addr.sin_family = AF_INET;
			server_addr.sin_port = htons(port);
			int conversion_status = inet_pton(AF_INET, ip_addr, &server_addr.sin_addr);
			if (conversion_status == 0) {
				close(soc_df);
				return -3;
			}
			addr_len = sizeof(server_addr);
			addr = (struct sockaddr *)&server_addr;
			addr_len = sizeof(server_addr);
			break;
		} case (AF_INET6): {
			memset(&server_addr6, 0, sizeof(server_addr6));
            server_addr6.sin6_family = AF_INET6;
            server_addr6.sin6_port = htons(port);
            if (inet_pton(AF_INET6, ip_addr, &server_addr6.sin6_addr) != 1) {
                close(soc_df);
                return -3;
            }
            addr = (struct sockaddr *)&server_addr6;
            addr_len = sizeof(server_addr6);
            break;
		}
	}

	int connect_status = connect(soc_df, addr, addr_len);
	if (connect_status < 0) {
		close(soc_df);
		return -4;
	}

	*soc = malloc(sizeof(soc_client_socket));
	if (*soc == NULL) {
		close(soc_df);
		return -5;
	}
	(*soc) -> socket_df = soc_df;
	(*soc) -> address_type = soc_addr;
	(*soc) -> non_block_status = 0;

	return 1;
}

int soc_get_connection_info(soc_client_socket *soc, char *peer_addr, int *local_port) {
	struct sockaddr_in peer;
	struct sockaddr_in local;
	socklen_t peer_size = sizeof(peer);
	socklen_t local_size = sizeof(local);
	getpeername(soc -> socket_df, (struct sockaddr *)&peer, &peer_size);
	getsockname(soc -> socket_df, (struct sockaddr *)&local, &local_size);
	(*local_port) = ntohs(peer.sin_port);
	inet_ntop(AF_INET, &peer.sin_addr, peer_addr, (size_t) 64);
	return 1;
}

int soc_set_socket_nonblocking(soc_client_socket *soc) {
	// ----- get the current flags of the socket -----
	int flags = fcntl(soc->socket_df, F_GETFL);
	if (flags == -1) return -1;

	// ----- add non-blocking flag into the file descriptor
	int status = fcntl(soc->socket_df, F_SETFL, flags | O_NONBLOCK);
	if (status == -1) return -2;

	// ----- update the status of non-block -----
	soc->non_block_status = 1;

	return 1;
}

int soc_read_nonblock (const soc_client_socket *soc, void *buffer, const size_t data_len, size_t *received) {
	// ----- checking params -----
	if (soc == NULL || buffer == NULL || soc->non_block_status != 1 || data_len < 1) return -1;

	// ----- converting general pointer to bytes -----
	uint8_t *byte_buffer = (uint8_t *) buffer;
	while (received < data_len) {
		ssize_t n = read (soc->socket_df, byte_buffer + *received, data_len - *received);

		// ----- keep reading until meet data_len or buffer is empty -----
		if (n > 0) {
			received += (size_t) n;
			continue;
		}
		// ----- the peer is closed -----
		else if (n == 0) return -2;
		// ----- inspect errno for interrupted by signal, immediate retry -----
		else if (errno == EINTR) continue;
		// ----- buffer is empty but received < data_length, continue on next kevent -----
		else if (errno == EAGAIN || EAGAIN == EWOULDBLOCK) return 2;
		// ----- in other case is just read error -----
		else return -3;
	}
	return 1;
}

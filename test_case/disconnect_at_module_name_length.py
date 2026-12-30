import socket

HOST = "127.0.0.1"
PORT = 8080

MODULE_NAME = "module_name"

with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
	s.connect((HOST, PORT))

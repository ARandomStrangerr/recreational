import socket
import time;

HOST = "127.0.0.1"  # Localhost
PORT = 8080        # Non-privileged port (> 1023)
MODULE_NAME = "testModule2"

with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
	s.connect((HOST,PORT));
	s.sendall(len(MODULE_NAME).to_bytes(4, byteorder="big"))
	s.sendall(MODULE_NAME.encode());

	time.sleep(5);

	buffer = b"";
	buffer += s.recv(4096);
	print(buffer);

	time.sleep(10);

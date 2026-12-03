import socket
import time;

HOST = "127.0.0.1"  # Localhost
PORT = 8080        # Non-privileged port (> 1023)
MODULE_NAME = "testModule1"

TO_MODULE_NAME = "testModule2";
BODY_MSG = "BODY MESSAGE";
STATUS_CODE = 1;
MSG_ID:str = "0"* 16;

with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
	s.connect((HOST,PORT));
	s.sendall(len(MODULE_NAME).to_bytes(4, byteorder="big"))
	s.sendall(MODULE_NAME.encode());

	time.sleep(5);

	s.sendall(len(TO_MODULE_NAME).to_bytes(4, byteorder="big"));
	s.sendall(len(BODY_MSG).to_bytes(4, byteorder="big"));
	s.sendall(STATUS_CODE.to_bytes(4, byteorder="big"));
	s.sendall(MSG_ID.encode());

	s.sendall(TO_MODULE_NAME.encode());
	s.sendall(BODY_MSG.encode());

	time.sleep(10);

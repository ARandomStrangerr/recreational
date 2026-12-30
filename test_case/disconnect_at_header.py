import socket

HOST = "127.0.0.1"
PORT = 8080
MODULE_NAME = "moduleName"

with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
    s.connect((HOST, PORT))
    s.sendall(len(MODULE_NAME).to_bytes(4, byteorder="big"))
    s.sendall(MODULE_NAME.encode())

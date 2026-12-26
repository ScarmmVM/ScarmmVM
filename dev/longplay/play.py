import os, socket, sys
s = socket.socket(socket.AF_UNIX); s.connect(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'session.sock'))
s.sendall((' '.join(sys.argv[1:]) + '\n').encode())
print(s.makefile().read(), end='')

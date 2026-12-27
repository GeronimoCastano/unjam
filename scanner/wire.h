/* Sockets for the local network. Nothing here knows what a printer says; the Kestrel files do. */

/* Sends the bytes of the file `question` to host:port and writes the whole reply to the file `answer`.
   0 is done, 1 no such device, 2 no connection, 3 no reply in time, 4 a file failed, 5 stopped. */
int wire_ask(const char *host, int port, const char *question, const char *answer);

/* Ends the wire_ask or wire_look that runs now, on another thread. */
void wire_stop(void);

/* Looks for printers for `ms` milliseconds. Each line of the file `answer` holds the service, the name,
   the host and the port, with a tab between them. 0 is done, 4 a failed file, 5 stopped, 6 no network. */
int wire_look(int ms, const char *answer);

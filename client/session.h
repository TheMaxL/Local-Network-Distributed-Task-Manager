/*
 * session.h - connect to the server and say HELLO (M5).
 */
#ifndef LANTASKER_SESSION_H
#define LANTASKER_SESSION_H

/*
 * Returns a socket that is ready for requests; the caller must close() it.
 * On failure, prints the reason and returns -1.
 */
int session_open(const char *server_ip);

#endif /* LANTASKER_SESSION_H */

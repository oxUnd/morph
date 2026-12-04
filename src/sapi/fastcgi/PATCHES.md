# FastCGI runtime boundary

The adapter uses the public asynchronous runtime client protocol for all core
operations. It has no weak-symbol execution bridge, synchronous turn facade,
core database connection, duplicate runtime pool, or SQL event/action transport.

Web persistence uses only the dedicated `persistence/orm/fcgi_*` models and an
independent Web database. See [deployment and API contracts](README.md).

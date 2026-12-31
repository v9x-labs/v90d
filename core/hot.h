/* Included before every file of libv90modem in the box's build (libv90m.mk):
 * each function that the library marks as hot gets a section of its own,
 * named after its file and line, so that hot.py can place it by itself. */
#define V90M_HOT_TEXT_(n) #n
#define V90M_HOT_TEXT(n) V90M_HOT_TEXT_(n)
#define V90M_HOT __attribute__((section(".text.v90m_hot." __FILE_NAME__ "." V90M_HOT_TEXT(__LINE__))))

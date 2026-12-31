#ifndef RS_MSG_UTILS_H_
#define RS_MSG_UTILS_H_

//#define MIN(x, y) (((x) < (y)) ? (x) : (y))

bool rsm_get_revision(char *dest, const char *src, int src_len);
int rsm_get_revision_new(char *dest, int dest_len, const char *src, int src_len);
int rsm_get_boardcpu(char *dest, int dest_len, const char *src, int src_len);

char *rsm_charafterstr(const char *haystack, const char *needle, int length);


bool rsm_label_compare(const char *rs_label, const char *label);

char *compareAndCareStrings(const char *last_message, const char *original, const char *search);
const char *stripCaretFromFrontOfString(const char *str);

bool rsm_isempy(const char *src, int length);
char *rsm_strstr(const char *haystack, const char *needle);
//char *rsm_strnstr(const char *haystack, const char *needle, int length);
char *rsm_strnstr(const char *haystack, const char *needle, size_t slen);
char *rsm_strncasestr(const char *haystack, const char *needle, size_t length);

//int rsm_strncasestr_int(const char *haystack, const char *needle_txt, const int needle_int, size_t slen);
bool rsm_strncasehasint(const char *haystack, const char *needle_txt, const unsigned int needle_int, size_t slen);


char *rsm_lastindexof(const char *haystack, const char *needle, size_t length);

int rsm_strmatch(const char *haystack, const char *needle);
int rsm_strmatch_ignore(const char *haystack, const char *needle, int ignore_chars);

bool rsm_strmatch_pair(const char *haystack, const char *start_needle, const char *end_needle);
int rsm_strncpy(char *dest, const unsigned char *src, int dest_len, int src_len);
int rsm_strcmp(const char *s1, const char *s2);
int rsm_strncmp(const char *haystack, const char *needle, int length);
int rsm_strncpy_nul2sp(char *dest, const unsigned char *src, int dest_len, int src_len);
int rsm_atoi(const char* str);
float rsm_atof(const char* str);
char *rsm_strncpycut(char *dest, const char *src, int dest_len, int src_len);
//char *rsm_char_replace(char *replaced , char *search, const char find, const char replace);
char *rsm_char_replace(char *replaced , char *search,  char *find,  char *replace);
char *rsm_nchar_replace(char *replaced, int replaced_len, char *search,  char *find,  char *replace);
int rsm_HHMM2min(char *message);

int rsm_countascii(const char *src);

#endif //RS_MSG_UTILS_H_

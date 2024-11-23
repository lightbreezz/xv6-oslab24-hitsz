#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "kernel/fs.h"
#include "user/user.h"


void find(char *path, char *filename) {
  int fd;
  struct stat st;
  //Could not open the directory .
  if ((fd = open(path, 0)) < 0) {
    fprintf(2, "find: cannot open %s\n", path);
    return;
  }
  // Could not stat the directory .
  if (fstat(fd, &st) < 0) {
    fprintf(2, "find: cannot stat %s\n", path);
    close(fd);
    return;
  }

  if(st.type == T_FILE) {
      fprintf(2, "find: %s not a directory.\n", path); //the path could be a file.
      return;
  }
  //start
    char buf[512];
    if (strlen(path) + 1 + DIRSIZ + 1 > sizeof buf) {
    printf("find: path too long\n");
    return ;
    }
    strcpy(buf, path);
    char *p = buf + strlen(buf);
    *p++ = '/';
    //read all the file in the directory
    struct dirent de;

    while (read(fd, &de, sizeof(de)) == sizeof(de)) {
    if (de.inum == 0) continue;
    if(strcmp(".",de.name) == 0 || strcmp("..",de.name) == 0){
        continue;
    }
    memmove(p, de.name, DIRSIZ);
    p[DIRSIZ] = 0;

    if (stat(buf, &st) < 0) {
        printf("find: cannot stat %s\n", buf);
        continue;
    }
    if(st.type == T_DIR){
        if(strcmp(filename, de.name)==0){
            printf("%s\n", buf);
        }//if the dir match, then output(or the second and fourth test cases will be failed)
        find(buf, filename);
    }else if(st.type == T_FILE){
        if(strcmp(filename, de.name)==0){
            printf("%s\n", buf);
        }
    }
    }
  close(fd);
}


int main(int argc, char *argv[]) {
  if (argc != 3) {
    printf("Wrong argument num! Usage like this: find <path> <name>\n");
    exit(-1);
  }
  char *path = argv[1];
  char *filename = argv[2];
  find(path, filename);
  exit(0);
}

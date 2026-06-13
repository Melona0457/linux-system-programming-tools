#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <time.h>

// 리눅스에서 허용되는 최대 경로 길이와 파일 이름 길이
#define PATH_MAX 4096
#define NAME_MAX 255

// 링크드 리스트 노드 구조체 (디렉토리 엔트리)
//  - 각 파일(또는 디렉토리)에 대한 이름, stat 정보, 그리고 다음 노드 포인터
typedef struct entry_node {
    char *name;          // 파일(디렉토리) 이름
    struct stat st;      // 파일 정보 (stat 결과)
    struct entry_node *next;
} entry_t;

/*
  방문 기록(visited) 노드 구조체 (무한 루프 방지용)
  - 디렉토리 트리 탐색 시 동일 (dev, ino)를 재방문하지 않도록 사용
  - dev, ino는 파일 시스템에서 고유하게 식별 가능한 정보
*/
typedef struct visited_node {
    dev_t dev;           // st_dev (디바이스 번호)
    ino_t ino;           // st_ino (inode 번호)
    struct visited_node *next;
} visited_t;

// 전역 방문 리스트 (디렉토리 무한 루프 방지)
static visited_t *g_visited = NULL;

/*
  "정리된 파일" -> "원본 경로" 매핑을 위한 구조체
   - dstFile(정리된 위치)와 original(원본 경로)을 연결해둬서
     충돌 시 기존 원본 파일이 무엇이었는지 추적할 수 있도록 함
*/
typedef struct filemap_node {
    char arranged[PATH_MAX];  // 정리된(복사된) 파일 경로
    char original[PATH_MAX];  // 원본 파일 경로
    struct filemap_node *next;
} filemap_t;

// 전역 매핑 리스트
static filemap_t *g_filemap = NULL;

/*
  record_filemap:
   - 새로 복사된 파일 경로(arranged)와 원본 파일 경로(original)를 연결해둠
   - 충돌 상황에서 "이미 어떤 파일이 복사되었는지"를 추적하기 위해 사용
*/
static void record_filemap(const char *arranged, const char *original) {
    filemap_t *node = malloc(sizeof(filemap_t));
    if(!node) return;
    strncpy(node->arranged, arranged, PATH_MAX);
    node->arranged[PATH_MAX-1] = '\0';
    strncpy(node->original, original, PATH_MAX);
    node->original[PATH_MAX-1] = '\0';
    node->next = g_filemap;
    g_filemap = node;
}

/*
  find_original:
   - 이미 복사된 파일(arranged)에 대응하는 원본 파일(original)이 무엇인지 검색
   - filemap_list를 순회하여 확인
*/
static const char* find_original(const char *arranged) {
    filemap_t *cur = g_filemap;
    while(cur) {
        if(strcmp(cur->arranged, arranged)==0) {
            return cur->original;
        }
        cur = cur->next;
    }
    return NULL;
}

// 함수 프로토타입 선언
void help(void);
void help_tree(void);
void help_arrange(void);

void tree(const char *dirPath, int size_check, int perm_check);
void arrange(const char *dirPath, char **options, int optCount);

// tree 내부
static void tree_recursive(const char *path, int depth, int size_check, int perm_check, int parents_last[]);

// arrange 내부
static void arrange_recursive(const char *srcDir, const char *dstDir,
                              const char *exclude_list, const char *extension_list,
                              int seconds);

// 충돌, diff, vi
static int handle_conflict_menu(const char *fileA, const char *fileB);
static void do_diff(const char *fileA, const char *fileB);
static void do_vi(const char *filename);
static void remove_filemap(const char *arranged);

// 유틸 함수들
static void get_permission_string(mode_t mode, char *perm);
static void copy_file(const char *src, const char *dst);
static int is_directory(const char *path);
static int is_outside_home(const char *resolved);
static void make_directory_if_needed(const char *path);
static int file_modified_before(const char *path, int seconds);
static int match_extension(const char *filename, const char *extension_list);
static int should_exclude(const char *name, const char *exclude_list);

// 링크드 리스트
static entry_t *build_entry_list(const char *path);
static void free_entry_list(entry_t *head);

// 방문 체크
static int is_visited(dev_t dev, ino_t ino);
static void mark_visited(dev_t dev, ino_t ino);
static void clear_visited(void);

// 트리 카운팅용 전역 변수
static int dir_count = 0;
static int file_count = 0;

/*
  main 함수:
   - 사용자 입력(명령어 tree, arrange, help, exit 등)을 받고
   - 해당 명령어에 따라 tree(), arrange() 등을 호출
   - 그 외 명령어가 들어오면 help() 실행
*/
int main(void) {
    char *line = NULL;
    size_t bufsize = 0;
    ssize_t nread;

    while (1) {
        printf("00000000> ");
        nread = getline(&line, &bufsize, stdin);
        if (nread == -1) {
            fprintf(stderr, "getline error or EOF\n");
            free(line);
            exit(1);
        }
        if (line[nread - 1] == '\n') {
            line[nread - 1] = '\0';
        }
        // 빈 줄 입력 시 다시 프롬프트 표시
        if (strcmp(line, "") == 0) {
            continue;  
        }
        // exit 명령어 시 프로그램 종료
        if (strcmp(line, "exit") == 0) {
            printf("프로그램 종료\n");
            free(line);
            exit(0);
        }

        // 명령어와 인자 파싱
        char *cmd = strtok(line, " ");
        char *arg1 = strtok(NULL, " ");
        if (!cmd) {
            help();
            continue;
        }

        // tree 명령어
        if (strcmp(cmd, "tree") == 0) {
            if (!arg1) {
                help();
                continue;
            }
            // 두 번째 인자 옵션 파싱
            char *arg2 = strtok(NULL, " ");
            int size_check = 0;
            int perm_check = 0;
            if (arg2) {
                if (strcmp(arg2, "-s") == 0) {
                    size_check = 1;
                }
                else if (strcmp(arg2, "-p") == 0) {
                    perm_check = 1;
                }
                else if ((strcmp(arg2, "-sp") == 0) || (strcmp(arg2, "-ps") == 0)) {
                    size_check = 1;
                    perm_check = 1;
                }
                else {
                    help_tree();
                    continue;
                }
            }
            clear_visited();
            tree(arg1, size_check, perm_check);
        }
        // arrange 명령어
        else if (strcmp(cmd, "arrange") == 0) {
            if (!arg1) {
                help_arrange();
                continue;
            }
            char *options[16];
            int optCount = 0;
            char *tok;
            // 최대 16개까지 옵션 파싱
            while ((tok = strtok(NULL, " ")) && optCount < 16) {
                options[optCount++] = tok;
            }
            clear_visited();
            arrange(arg1, options, optCount);
        }
        // 그 외 명령어
        else {
            help();
        }
    }

    free(line);
    return 0;
}

// help, help_tree, help_arrange - 사용자 도움말 출력 함수들
void help(void) {
    printf("Usage:\n");
    printf("  > tree <DIR_PATH> [OPTION]...\n");
    printf("    <none> : Display the directory structure recursively if <DIR_PATH> is a directory\n");
    printf("    -s : Display the directory structure recursively if <DIR_PATH> is a directory, including the size of each file\n");
    printf("    -p : Display the directory structure recursively if <DIR_PATH> is a directory, including the permissions of each directory and file\n");
    printf("  > arrange <DIR_PATH> [OPTION]...\n");
    printf("    <none> : Arrange the directory if <DIR_PATH> is a directory\n");
    printf("    -d <output_path> : Specify the output directory <output_path> where <DIR_PATH> will be arranged if <DIR_PATH> is a directory\n");
    printf("    -t <seconds> : Only arrange files that were modified more than <seconds> seconds ago\n");
    printf("    -x <exclude_path1, exclude_path2, ...> : Arrange the directory if <DIR_PATH> is a directory except for the files inside <exclude_path> directory\n");
    printf("    -e <extension1, extension2, ...> : Arrange the directory with the specified extension <extension1, extension2, ...>\n");
    printf("  > help [COMMAND]\n");
    printf("  > exit\n");
}

void help_tree(void) {
    printf("Usage:\n");
    printf("  > tree <DIR_PATH> [OPTION]...\n");
    printf("    <none> : Display the directory structure recursively if <DIR_PATH> is a directory\n");
    printf("    -s : Display the directory structure recursively if <DIR_PATH> is a directory, including the size of each file\n");
    printf("    -p : Display the directory structure recursively if <DIR_PATH> is a directory, including the permissions of each directory and file\n");
}

void help_arrange(void) {
    printf("Usage:\n");
    printf("  > arrange <DIR_PATH> [OPTION]...\n");
    printf("    <none> : Arrange the directory if <DIR_PATH> is a directory\n");
    printf("    -d <output_path> : Specify the output directory <output_path> where <DIR_PATH> will be arranged if <DIR_PATH> is a directory\n");
    printf("    -t <seconds> : Only arrange files that were modified more than <seconds> seconds ago\n");
    printf("    -x <exclude_path1, exclude_path2, ...> : Arrange the directory if <DIR_PATH> is a directory except for the files inside <exclude_path> directory\n");
    printf("    -e <extension1, extension2, ...> : Arrange the directory with the specified extension <extension1, extension2, ...>\n");
}

/*
  tree:
   - dirPath를 받아 해당 디렉토리 구조를 트리 형태로 출력
   - size_check, perm_check 옵션에 따라 파일 크기, 권한을 추가로 표시
*/
void tree(const char *dirPath, int size_check, int perm_check)
{
    if (strlen(dirPath) > PATH_MAX) {
        printf("Error: path too long\n");
        return;
    }
    char resolved[PATH_MAX];
    if (!realpath(dirPath, resolved)) {
        help_tree();
        return;
    }
    if (strlen(resolved) > PATH_MAX) {
        printf("Error: resolved path too long\n");
        return;
    }
    // 사용자의 홈 디렉토리를 벗어났는지 검사
    if (is_outside_home(resolved)) {
        printf("Error: <%s> is outside home dir\n", dirPath);
        return;
    }
    // 디렉토리가 맞는지 검사
    if (!is_directory(resolved)) {
        help_tree();
        return;
    }

    dir_count = 0;
    file_count = 0;

    struct stat st;
    if (stat(resolved, &st) < 0) {
        help_tree();
        return;
    }

    // 옵션에 따라 퍼미션/사이즈 출력
    if (size_check || perm_check) {
        char perm[11] = {0};
        get_permission_string(st.st_mode, perm);
        if (size_check && perm_check) {
            printf("[%s %ld] %s\n", perm, (long)st.st_size, dirPath);
        } else if (size_check) {
            printf("[%ld] %s\n", (long)st.st_size, dirPath);
        } else {
            printf("[%s] %s\n", perm, dirPath);
        }
    } else {
        printf("%s\n", dirPath);
    }

    dir_count++;
    int parents_last[256] = {0};
    parents_last[0] = 1;

    // tree_recursive를 통해 실제 트리 구조를 깊이 우선 탐색
    tree_recursive(resolved, 0, size_check, perm_check, parents_last);

    printf("%d directories, %d files\n", dir_count, file_count);
}

/*
  tree_recursive:
   - 재귀적으로 디렉토리를 탐색하면서 트리 형태로 출력
   - depth에 따라 들여쓰기(├─, └─ 등)와 부모의 마지막 여부(parents_last) 등을 처리
*/
static void tree_recursive(const char *path, int depth, int size_check, int perm_check, int parents_last[])
{
    entry_t *head = build_entry_list(path);
    if (!head) return;

    int total = 0;
    for (entry_t *c = head; c; c = c->next) {
        total++;
    }

    int index = 0;
    for (entry_t *curr = head; curr; curr = curr->next, index++) {
        // 트리 형태의 들여쓰기
        for (int level = 0; level < depth; level++) {
            if (parents_last[level]) printf("   ");
            else printf("│  ");
        }
        int is_last = (index == total - 1);
        if (is_last) printf("└─ ");
        else         printf("├─ ");

        // 옵션에 따라 권한/크기 출력
        if (perm_check || size_check) {
            char perm[11] = {0};
            if (perm_check) {
                get_permission_string(curr->st.st_mode, perm);
                printf("[%s", perm);
            }
            if (size_check) {
                if (perm_check) printf(" %ld]", (long)curr->st.st_size);
                else            printf("[%ld]", (long)curr->st.st_size);
            }
            if (!size_check && perm_check) printf("]");
            printf(" ");
        }

        // 디렉토리인 경우
        if (S_ISDIR(curr->st.st_mode)) {
            printf("%s/\n", curr->name);
            dir_count++;

            // 이미 방문한 디렉토리는 무한 루프 방지를 위해 다시 탐색하지 않음
            if (!is_visited(curr->st.st_dev, curr->st.st_ino)) {
                mark_visited(curr->st.st_dev, curr->st.st_ino);
                parents_last[depth] = is_last;

                char childPath[PATH_MAX];
                snprintf(childPath, sizeof(childPath), "%s/%s", path, curr->name);
                tree_recursive(childPath, depth + 1, size_check, perm_check, parents_last);
            }
        }
        // 일반 파일인 경우
        else if (S_ISREG(curr->st.st_mode)) {
            printf("%s\n", curr->name);
            file_count++;
        }
        else {
            // 그 외(심볼릭 링크 등)는 무시
        }
    }
    free_entry_list(head);
}

/*
  arrange:
   - dirPath 아래에 있는 파일들을 확장자별로 분류하여 정리
   - -d, -t, -x, -e 등 옵션을 처리
*/
void arrange(const char *dirPath, char **options, int optCount)
{
    if (strlen(dirPath) > PATH_MAX) {
        printf("Error: path too long\n");
        return;
    }
    char resolved[PATH_MAX];
    if (!realpath(dirPath, resolved)) {
        printf("%s does not exist\n", dirPath);
        return;
    }
    if (strlen(resolved) > PATH_MAX) {
        printf("Error: resolved path too long\n");
        return;
    }
    if (is_outside_home(resolved)) {
        printf("%s is outside the home directory\n", dirPath);
        return;
    }
    if (!is_directory(resolved)) {
        printf("%s is not a directory\n", dirPath);
        return;
    }

    char *output_path = NULL;
    int seconds = 0;
    char *exclude_list = NULL;
    char *extension_list = NULL;

    // 옵션 파싱
    int i = 0;
    while (i < optCount) {
        if (strcmp(options[i], "-d") == 0) {
            if (i+1 < optCount) {
                output_path = options[i+1];
                i += 2;
            } else {
                printf("Error: -d <output_path>\n");
                return;
            }
        }
        else if (strcmp(options[i], "-t") == 0) {
            if (i+1 < optCount) {
                seconds = atoi(options[i+1]);
                i += 2;
            } else {
                printf("Error: -t <seconds>\n");
                return;
            }
        }
        else if (strcmp(options[i], "-x") == 0) {
            if (i+1 < optCount) {
                exclude_list = options[i+1];
                i += 2;
            } else {
                printf("Error: -x <exclude_list>\n");
                return;
            }
        }
        else if (strcmp(options[i], "-e") == 0) {
            if (i+1 < optCount) {
                extension_list = options[i+1];
                i += 2;
            } else {
                printf("Error: -e <extension_list>\n");
                return;
            }
        }
        else {
            help_arrange();
            return;
        }
    }

    // 정리될 디렉토리 경로 결정
    char arrangedDir[PATH_MAX];
    {
        char cwd[PATH_MAX];
        if (!realpath(".", cwd)) {
            perror("realpath");
            return;
        }
        if (output_path) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
            snprintf(arrangedDir, sizeof(arrangedDir), "%s/%s", cwd, output_path);
#pragma GCC diagnostic pop
        } else {
            const char *base = strrchr(resolved, '/');
            if (!base) base = resolved;
            else base++;
            char tmp[NAME_MAX+32];
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
            snprintf(tmp, sizeof(tmp), "%s_arranged", base);
            snprintf(arrangedDir, sizeof(arrangedDir), "%s/%s", cwd, tmp);
#pragma GCC diagnostic pop
        }
    }

    make_directory_if_needed(arrangedDir);

    // arrange_recursive를 통해 실제 파일 정리
    arrange_recursive(resolved, arrangedDir, exclude_list, extension_list, seconds);

    printf("%s arranged\n", dirPath);
}

/*
  arrange_recursive:
   - srcDir를 재귀적으로 탐색
   - exclude_list에 해당하는 이름 제외
   - extension_list에 해당하는 확장자만 정리하거나, 전체를 확장자별 폴더로 복사
   - 충돌 발생 시 handle_conflict_menu()를 통해 사용자에게 선택받음
*/
static void arrange_recursive(const char *srcDir, const char *dstDir,
                              const char *exclude_list, const char *extension_list,
                              int seconds)
{
    entry_t *head = build_entry_list(srcDir);
    if (!head) return;

    for (entry_t *curr = head; curr; curr = curr->next) {
        if (should_exclude(curr->name, exclude_list)) {
            continue;
        }

        char srcPath[PATH_MAX];
        snprintf(srcPath, sizeof(srcPath), "%s/%s", srcDir, curr->name);

        // 디렉토리라면 재귀적으로 들어감
        if (S_ISDIR(curr->st.st_mode)) {
            if (!is_visited(curr->st.st_dev, curr->st.st_ino)) {
                mark_visited(curr->st.st_dev, curr->st.st_ino);
                arrange_recursive(srcPath, dstDir, exclude_list, extension_list, seconds);
            }
        }
        // 파일 처리
        else if (S_ISREG(curr->st.st_mode)) {
            if (seconds > 0) {
                if (!file_modified_before(srcPath, seconds)) {
                    continue;
                }
            }
            if (extension_list) {
                if (!match_extension(curr->name, extension_list)) {
                    continue;
                }
            }
            // 확장자별 디렉토리로 이동(복사)
            char extDir[PATH_MAX];
            const char *dot = strrchr(curr->name, '.');
            if (dot && dot != curr->name) {
                char extName[NAME_MAX];
                snprintf(extName, sizeof(extName), "%s", dot+1);
                snprintf(extDir, sizeof(extDir), "%s/%s", dstDir, extName);
            } else {
                snprintf(extDir, sizeof(extDir), "%s/noext", dstDir);
            }
            make_directory_if_needed(extDir);

            char dstFile[PATH_MAX];
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-truncation"
            snprintf(dstFile, sizeof(dstFile), "%s/%s", extDir, curr->name);
#pragma GCC diagnostic pop

            // 이미 존재한다면 충돌
            struct stat st2;
            if (stat(dstFile, &st2) == 0) {
                const char *origB = find_original(dstFile);
                if(origB) {
                    // origB: 이미 복사된 원본, srcPath: 새로 복사하려는 원본
                    int choice = handle_conflict_menu(srcPath, origB);
                    if (choice == 10) {  // select 1
                        copy_file(srcPath, dstFile);
                        record_filemap(dstFile, srcPath);
                    }
                    else if (choice == 20) { // select 2
                        copy_file(origB, dstFile);
                        record_filemap(dstFile, origB);
                    }
                    else if (choice == 1) {  // diff
                        do_diff(srcPath, origB);
                    }
                    else if (choice == 2) {  // vi
                        do_vi(srcPath);
                    }
                    else { // do not select
                        remove(dstFile);         // 이미 복사된 파일 삭제
                        remove_filemap(dstFile); 
                    }
                }
                else {
                    // map에 없다면, dstFile vs srcPath
                    int choice = handle_conflict_menu(srcPath, dstFile);
                    if (choice == 10) {  // select 1
                        copy_file(srcPath, dstFile);
                        record_filemap(dstFile, srcPath);
                    }
                    else if (choice == 20) { // select 2 => dstFile 그대로 유지
                    }
                    else if (choice == 1) {  // diff
                        do_diff(srcPath, dstFile);
                    }
                    else if (choice == 2) {  // vi
                        do_vi(srcPath);
                    }
                    else { // do not select
                        remove(dstFile);
                        remove_filemap(dstFile);
                    }
                }
            }
            else {
                // 새로 복사
                copy_file(srcPath, dstFile);
                record_filemap(dstFile, srcPath);
            }
        }
    }
    free_entry_list(head);
}

/*
  handle_conflict_menu:
   - 충돌 발생 시 사용자 입력에 따라 select 1/2, diff, vi, do not select를 처리
   - select 1 => return 10
   - select 2 => return 20
   - diff => return 1
   - vi => return 2
   - do not select => return 3
*/
static int handle_conflict_menu(const char *fileA, const char *fileB) {
    char *files[3];
    files[1] = (char*)fileA;
    files[2] = (char*)fileB;

    while (1) {
        printf("1. %s\n", fileA);
        printf("2. %s\n", fileB);
        printf("\nchoose an option:\n");
        printf("0. select [num]\n1. diff [num1] [num2]\n2. vi [num]\n3. do not select\n");
        printf("> ");

        char line[256];
        if (!fgets(line, sizeof(line), stdin)) {
            return 3; 
        }
        line[strcspn(line, "\n")] = 0;
        if (strcmp(line, "") == 0) {
            continue;
        }

        char *cmd = strtok(line, " ");
        if (!cmd) continue;

        if (strcmp(cmd, "select") == 0) {
            char *arg = strtok(NULL, " ");
            if (!arg) {
                printf("Usage: select [1 or 2]\n");
                continue;
            }
            int num = atoi(arg);
            if (num == 1) {
                return 10; // select 1
            }
            else if (num == 2) {
                return 20; // select 2
            }
            else {
                printf("Invalid number (1 or 2)\n");
                continue;
            }
        }
        else if (strcmp(cmd, "diff") == 0) {
            char *arg1 = strtok(NULL, " ");
            char *arg2 = strtok(NULL, " ");
            if (!arg1 || !arg2) {
                printf("Usage: diff [1] [2]\n");
                continue;
            }
            int n1 = atoi(arg1);
            int n2 = atoi(arg2);
            if ((n1!=1 && n1!=2) || (n2!=1 && n2!=2) || (n1==n2)) {
                printf("Invalid usage. ex) diff 1 2\n");
                continue;
            }
            pid_t pid = fork();
            if (pid<0) {
                perror("fork");
                continue;
            }
            if (pid==0) {
                execlp("diff", "diff", files[n1], files[n2], (char*)NULL);
                perror("execlp diff");
                _exit(1);
            } else {
                int status;
                waitpid(pid, &status, 0);
                if(WIFEXITED(status)) {
                    int code = WEXITSTATUS(status);
                    if(code==0) {
                        printf("=> 두 파일은 같습니다.\n");
                    } else {
                        printf("=> 두 파일은 다릅니다. (diff exit code=%d)\n", code);
                    }
                }
            }
        }
        else if (strcmp(cmd, "vi") == 0) {
            char *arg = strtok(NULL, " ");
            if(!arg) {
                printf("Usage: vi [1 or 2]\n");
                continue;
            }
            int num = atoi(arg);
            if(num!=1 && num!=2) {
                printf("Invalid number (1 or 2)\n");
                continue;
            }
            pid_t pid = fork();
            if(pid<0) {
                perror("fork");
                continue;
            }
            if(pid==0) {
                execlp("vi", "vi", files[num], (char*)NULL);
                perror("execlp vi");
                _exit(1);
            } else {
                int status;
                waitpid(pid, &status, 0);
            }
        }
        else if (strcmp(cmd, "do") == 0) {
            char *arg = strtok(NULL, " ");
            if(!arg || strcmp(arg,"not")!=0) {
                printf("Invalid command\n");
                continue;
            }
            char *arg2 = strtok(NULL, " ");
            if(!arg2 || strcmp(arg2,"select")!=0) {
                printf("Invalid command\n");
                continue;
            }
            return 3; 
        }
        else {
            printf("Invalid input\n");
        }
    }
}

/*
  do_diff, do_vi:
   - 실제로는 간단한 dummy 버전
   - do_diff는 파일 내용을 줄 단위로 비교
   - do_vi는 간단한 텍스트 편집 기능 제공
*/
static void do_diff(const char *fileA, const char *fileB) {
    FILE *fa = fopen(fileA, "r");
    FILE *fb = fopen(fileB, "r");
    if (!fa || !fb) {
        if (fa) fclose(fa);
        if (fb) fclose(fb);
        return;
    }
    printf("\n[Dummy Diff: %s vs %s]\n", fileA, fileB);

    char bufA[256], bufB[256];
    int lineNum = 1;
    while (1) {
        char *rA = fgets(bufA, sizeof(bufA), fa);
        char *rB = fgets(bufB, sizeof(bufB), fb);
        if (!rA && !rB) {
            break;
        }
        if (!rA) {
            printf("Line %d: EOF in A, B: %s", lineNum, bufB);
        }
        else if (!rB) {
            printf("Line %d: A: %sB: EOF in B", lineNum, bufA);
        }
        else {
            if (strcmp(bufA, bufB) != 0) {
                printf("Line %d:\n A: %s B: %s", lineNum, bufA, bufB);
            }
        }
        lineNum++;
    }
    fclose(fa);
    fclose(fb);
    printf("[End of dummy diff]\n");
}

static void do_vi(const char *filename) {
    FILE *f = fopen(filename, "r");
    if (!f) {
        printf("Cannot open %s\n", filename);
        return;
    }
    char **lines = NULL;
    size_t count = 0;
    size_t capacity = 0;

    char buf[256];
    while (fgets(buf, sizeof(buf), f)) {
        if (count >= capacity) {
            size_t newcap = (capacity == 0 ? 16 : capacity * 2);
            char **tmp = realloc(lines, newcap * sizeof(char*));
            if (!tmp) {
                fclose(f);
                free(lines);
                return;
            }
            lines = tmp;
            capacity = newcap;
        }
        lines[count] = strdup(buf);
        count++;
    }
    fclose(f);

    printf("\n[Dummy vi: type 'quit' to exit, 'show' to list, 'edit <num>' to edit]\n");
    while (1) {
        printf("(vi) > ");
        if (!fgets(buf, sizeof(buf), stdin)) break;
        buf[strcspn(buf, "\n")] = 0;

        if (strcmp(buf, "quit") == 0) {
            break;
        }
        else if (strcmp(buf, "show") == 0) {
            for (size_t i = 0; i < count; i++) {
                printf("%zu: %s", i, lines[i]);
            }
        }
        else if (strncmp(buf, "edit ", 5) == 0) {
            int ln = atoi(buf+5);
            if (ln < 0 || (size_t)ln >= count) {
                printf("Invalid line number\n");
            } else {
                printf("Current: %s", lines[ln]);
                printf("New text: ");
                if (!fgets(buf, sizeof(buf), stdin)) continue;
                free(lines[ln]);
                lines[ln] = strdup(buf);
            }
        }
        else {
            printf("Commands: quit, show, edit <num>\n");
        }
    }

    f = fopen(filename, "w");
    if (!f) {
        for (size_t i = 0; i < count; i++) {
            free(lines[i]);
        }
        free(lines);
        return;
    }
    for (size_t i = 0; i < count; i++) {
        fputs(lines[i], f);
        free(lines[i]);
    }
    free(lines);
    fclose(f);
    printf("[Saved %s]\n", filename);
}

/*
  get_permission_string:
   - mode(파일 모드) 정보를 보고, 권한 문자열(예: -rw-r--r--)을 생성
*/
static void get_permission_string(mode_t mode, char *perm) {
    perm[0] = (S_ISDIR(mode)) ? 'd' : '-';
    perm[1] = (mode & S_IRUSR) ? 'r' : '-';
    perm[2] = (mode & S_IWUSR) ? 'w' : '-';
    perm[3] = (mode & S_IXUSR) ? 'x' : '-';
    perm[4] = (mode & S_IRGRP) ? 'r' : '-';
    perm[5] = (mode & S_IWGRP) ? 'w' : '-';
    perm[6] = (mode & S_IXGRP) ? 'x' : '-';
    perm[7] = (mode & S_IROTH) ? 'r' : '-';
    perm[8] = (mode & S_IWOTH) ? 'w' : '-';
    perm[9] = (mode & S_IXOTH) ? 'x' : '-';
    perm[10] = '\0';
}

/*
  copy_file:
   - src 경로의 파일을 dst 경로로 이진 복사
   - fopen/fread/fwrite 사용
*/
static void copy_file(const char *src, const char *dst) {
    FILE *fsrc = fopen(src, "rb");
    if (!fsrc) return;
    FILE *fdst = fopen(dst, "wb");
    if (!fdst) {
        fclose(fsrc);
        return;
    }
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), fsrc)) > 0) {
        fwrite(buf, 1, n, fdst);
    }
    fclose(fsrc);
    fclose(fdst);
}

/*
  is_directory:
   - path가 디렉토리인지 여부 확인
*/
static int is_directory(const char *path) {
    struct stat st;
    if (stat(path, &st) < 0) return 0;
    return S_ISDIR(st.st_mode);
}

/*
  is_outside_home:
   - 절대경로 resolved가 HOME 디렉토리 밖인지 판별
   - 환경변수 HOME을 기준으로 비교
*/
static int is_outside_home(const char *resolved) {
    char homePath[PATH_MAX];
    if (!realpath(getenv("HOME"), homePath)) {
        return 0;
    }
    size_t hl = strlen(homePath);
    if (strncmp(resolved, homePath, hl) != 0) {
        return 1;
    }
    if (resolved[hl] == '\0' || resolved[hl] == '/') {
        return 0;
    }
    return 1;
}

/*
  make_directory_if_needed:
   - path 경로가 디렉토리로 존재하지 않으면 mkdir(0755)
*/
static void make_directory_if_needed(const char *path) {
    struct stat st;
    if (stat(path, &st) == 0) {
        if (!S_ISDIR(st.st_mode)) {
            // 파일이 이미 존재
        }
        return;
    }
    mkdir(path, 0755);
}

/*
  file_modified_before:
   - path 파일의 마지막 수정 시간이 seconds보다 오래됐는지 확인
*/
static int file_modified_before(const char *path, int seconds) {
    struct stat st;
    if (stat(path, &st) < 0) return 0;
    time_t now = time(NULL);
    double diff = difftime(now, st.st_mtime);
    return (diff > seconds) ? 1 : 0;
}

/*
  match_extension:
   - filename의 확장자가 extension_list(콤마로 구분된 문자열) 중 하나와 일치하는지 검사
*/
static int match_extension(const char *filename, const char *extension_list) {
    const char *dot = strrchr(filename, '.');
    if (!dot || dot == filename) {
        return 0;
    }
    char ext[NAME_MAX];
    snprintf(ext, sizeof(ext), "%s", dot+1);

    char *tmp = strdup(extension_list);
    if (!tmp) return 0;
    int matched = 0;
    char *tk = strtok(tmp, ",");
    while (tk) {
        if (strcmp(tk, ext) == 0) {
            matched = 1;
            break;
        }
        tk = strtok(NULL, ",");
    }
    free(tmp);
    return matched;
}

/*
  should_exclude:
   - exclude_list(콤마로 구분된 문자열)에 해당 파일/디렉토리 이름이 있는지 검사
*/
static int should_exclude(const char *name, const char *exclude_list) {
    if (!exclude_list) return 0;
    char *tmp = strdup(exclude_list);
    if (!tmp) return 0;
    int ex = 0;
    char *tk = strtok(tmp, ",");
    while (tk) {
        if (strcmp(tk, name) == 0) {
            ex = 1;
            break;
        }
        tk = strtok(NULL, ",");
    }
    free(tmp);
    return ex;
}

/*
  build_entry_list:
   - scandir로 path 아래 파일/디렉토리 목록을 읽고, alphasort로 정렬된 순서대로
     링크드 리스트를 만든 뒤, head를 반환
*/
static entry_t *build_entry_list(const char *path) {
    struct dirent **namelist;
    int n = scandir(path, &namelist, NULL, alphasort);
    if (n < 0) {
        return NULL;
    }

    entry_t *head = NULL;
    for (int i = n - 1; i >= 0; i--) {
        if (namelist[i]->d_name[0] == '.') {
            free(namelist[i]);
            continue;
        }
        entry_t *node = malloc(sizeof(entry_t));
        if (!node) {
            free(namelist[i]);
            continue;
        }
        node->name = strdup(namelist[i]->d_name);
        node->next = NULL;

        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", path, namelist[i]->d_name);
        if (stat(full, &node->st) < 0) {
            free(node->name);
            free(node);
            free(namelist[i]);
            continue;
        }

        // head 앞으로 삽입
        node->next = head;
        head = node;

        free(namelist[i]);
    }
    free(namelist);
    return head;
}

/*
  free_entry_list:
   - build_entry_list로 생성된 링크드 리스트를 순회하며 메모리 해제
*/
static void free_entry_list(entry_t *head) {
    while (head) {
        entry_t *tmp = head;
        head = head->next;
        free(tmp->name);
        free(tmp);
    }
}

/*
  is_visited, mark_visited, clear_visited:
   - 디렉토리 (dev, ino) 조합을 통해 이미 방문한 적이 있는지 체크
   - 무한 루프 방지에 활용
*/
static int is_visited(dev_t dev, ino_t ino) {
    visited_t *cur = g_visited;
    while (cur) {
        if (cur->dev == dev && cur->ino == ino) {
            return 1;
        }
        cur = cur->next;
    }
    return 0;
}

static void mark_visited(dev_t dev, ino_t ino) {
    visited_t *node = malloc(sizeof(*node));
    node->dev = dev;
    node->ino = ino;
    node->next = g_visited;
    g_visited = node;
}

static void clear_visited(void) {
    visited_t *cur = g_visited;
    while (cur) {
        visited_t *tmp = cur;
        cur = cur->next;
        free(tmp);
    }
    g_visited = NULL;
}

/*
  remove_filemap:
   - "do not select" 시 이미 복사된 파일(dstFile)을 삭제한 뒤,
     filemap 리스트에서도 제거
*/
static void remove_filemap(const char *arranged) {
    filemap_t *prev = NULL, *cur = g_filemap;
    while (cur) {
        if (strcmp(cur->arranged, arranged) == 0) {
            if (prev) prev->next = cur->next;
            else      g_filemap = cur->next;
            free(cur);
            return;
        }
        prev = cur;
        cur = cur->next;
    }
}


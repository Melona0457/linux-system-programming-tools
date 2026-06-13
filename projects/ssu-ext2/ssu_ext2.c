#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>

#define STUDENT_ID        "00000000"
#define PROMPT_SUFFIX     "> "
#define BASE_BLOCK_SIZE   1024
#define EXT2_SUPER_MAGIC  0xEF53
#define MAX_TOKENS        16
#define MAX_PATH_LEN      256
#define PERM_STR_LEN      11

#define EXT2_DYNAMIC_REV  1
#define EXT2_GOOD_OLD_INODE_SIZE 128

// ext2 슈퍼블록 (확장 필드 포함)
struct ext2_super_block {
    uint32_t s_inodes_count;
    uint32_t s_blocks_count;
    uint32_t s_r_blocks_count;
    uint32_t s_free_blocks_count;
    uint32_t s_free_inodes_count;
    uint32_t s_first_data_block;
    uint32_t s_log_block_size;
    uint32_t s_log_frag_size;
    uint32_t s_blocks_per_group;
    uint32_t s_frags_per_group;
    uint32_t s_inodes_per_group;
    uint32_t s_mtime;
    uint32_t s_wtime;
    uint16_t s_mnt_count;
    uint16_t s_max_mnt_count;
    uint16_t s_magic;
    uint16_t s_state;
    uint16_t s_errors;
    uint16_t s_minor_rev_level;
    uint32_t s_lastcheck;
    uint32_t s_checkinterval;
    uint32_t s_creator_os;
    uint32_t s_rev_level;
    uint16_t s_def_resuid;
    uint16_t s_def_resgid;
    uint32_t s_first_ino;
    uint16_t s_inode_size;
    uint16_t s_block_group_nr;
    uint32_t s_feature_compat;
    uint32_t s_feature_incompat;
    uint32_t s_feature_ro_compat;
    uint8_t  s_uuid[16];
    char     s_volume_name[16];
    char     s_last_mounted[64];
    uint32_t s_algorithm_usage_bitmap;
};

// ext2 그룹 디스크립터
struct ext2_group_desc {
    uint32_t bg_block_bitmap;
    uint32_t bg_inode_bitmap;
    uint32_t bg_inode_table;
    uint16_t bg_free_blocks_count;
    uint16_t bg_free_inodes_count;
    uint16_t bg_used_dirs_count;
    uint16_t bg_pad;
    uint32_t bg_reserved[3];
};

#define EXT2_N_BLOCKS 15
// ext2 inode
struct ext2_inode {
    uint16_t i_mode;
    uint16_t i_uid;
    uint32_t i_size;
    uint32_t i_atime;
    uint32_t i_ctime;
    uint32_t i_mtime;
    uint32_t i_dtime;
    uint16_t i_gid;
    uint16_t i_links_count;
    uint32_t i_blocks;
    uint32_t i_flags;
    uint32_t i_osd1;
    uint32_t i_block[EXT2_N_BLOCKS];
    uint32_t i_generation;
    uint32_t i_file_acl;
    uint32_t i_dir_acl;
    uint32_t i_faddr;
    uint8_t  extra[12];
};

// 디렉토리 엔트리
struct ext2_dir_entry_2 {
    uint32_t inode;
    uint16_t rec_len;
    uint8_t  name_len;
    uint8_t  file_type;
    char     name[];
};

// 링크드 리스트 노드
struct dir_node {
    char name[MAX_PATH_LEN];
    uint32_t ino;
    struct dir_node *next;
};

// 전역 변수
int fd_img;
struct ext2_super_block sb;
struct ext2_group_desc *gd;
uint32_t block_size;
uint16_t actual_inode_size;

static int tree_dir_count_global;
static int tree_file_count_global;

// 함수 프로토타입
void print_program_usage(void);
void print_prompt(void);
int  read_superblock(void);
int  read_group_desc(void);
ssize_t read_block_data(uint32_t block_num, void *buffer);
int  read_inode(uint32_t ino, struct ext2_inode *inode_struct);
int  find_inode_by_path(const char *path, uint32_t *res_ino);
int  build_dir_list(uint32_t dir_ino, struct dir_node **head);
void free_dir_list(struct dir_node *head);
void traverse_tree_recursive(uint32_t current_dir_ino, char* prefix_str, int opt_r, int opt_s, int opt_p);
struct dir_node* reverse_dir_list(struct dir_node* head);
int  cmd_tree(int argc, char **argv);
int  cmd_print(int argc, char **argv);
int  cmd_help(int argc, char **argv);
int  tokenize_line(char *line, char **argv);
void format_perm(uint16_t mode, char *str);
void print_tree_usage_simple(void);
void print_tree_usage_full(void);
void print_print_usage_simple(void);
void print_print_usage_full(void);

// 프로그램 전체 사용법
void print_program_usage(void) {
    printf("Usage : ./ssu_ext2 <EXT2_IMAGE>\n");
}
// 프롬프트 출력
void print_prompt(void) {
    printf("%s%s", STUDENT_ID, PROMPT_SUFFIX);
}
// 권한 문자열 포맷
void format_perm(uint16_t mode, char *str) {
    str[0] = ((mode & 0xF000) == 0x4000) ? 'd' : '-';
    for (int i = 0; i < 3; i++) {
        str[1+i*3]   = (mode & (1 << (8-i*3))) ? 'r' : '-';
        str[1+i*3+1] = (mode & (1 << (7-i*3))) ? 'w' : '-';
        str[1+i*3+2] = (mode & (1 << (6-i*3))) ? 'x' : '-';
    }
    str[10] = '\0';
}
// 입력 줄 토큰화
int tokenize_line(char *line, char **argv) {
    int argc = 0;
    char *tok = strtok(line, " \t\n");
    while (tok && argc < MAX_TOKENS -1) {
        argv[argc++] = tok;
        tok = strtok(NULL, " \t\n");
    }
    argv[argc] = NULL;
    return argc;
}
// 슈퍼블록 읽기
int read_superblock(void) {
    if (lseek(fd_img, 1024, SEEK_SET) < 0) {
        perror("lseek superblock");
        return -1;
    }
    if (read(fd_img, &sb, sizeof(sb)) < (ssize_t)sizeof(sb)) {
        perror("read superblock");
        return -1;
    }
    if (sb.s_magic != EXT2_SUPER_MAGIC) {
        fprintf(stderr, "Error: Not an ext2 filesystem (magic number mismatch).\n");
        return -1;
    }
    block_size = BASE_BLOCK_SIZE << sb.s_log_block_size;
    if (sb.s_rev_level >= EXT2_DYNAMIC_REV && sb.s_inode_size >= EXT2_GOOD_OLD_INODE_SIZE) {
        actual_inode_size = sb.s_inode_size;
    } else {
        actual_inode_size = EXT2_GOOD_OLD_INODE_SIZE;
    }
    if (block_size == 0 || block_size > (1024 * 1024 * 128)) { 
        fprintf(stderr, "Error: Invalid block size calculated: %u\n", block_size);
        return -1;
    }
    return 0;
}
// 그룹 디스크립터 읽기
int read_group_desc(void) {
    uint32_t gd_block_offset_in_fs = sb.s_first_data_block + 1;
    off_t    actual_byte_offset  = (off_t)gd_block_offset_in_fs * block_size;
    int ngroups = (sb.s_blocks_count - sb.s_first_data_block + sb.s_blocks_per_group - 1) / sb.s_blocks_per_group;
    if (ngroups <= 0) {
        fprintf(stderr, "Error: Invalid number of block groups calculated: %d\n", ngroups);
        return -1;
    }
    if (lseek(fd_img, actual_byte_offset, SEEK_SET) < 0) {
        perror("lseek GDT");
        return -1;
    }
    gd = malloc(sizeof(struct ext2_group_desc) * ngroups);
    if (!gd) {
        fprintf(stderr, "Error: Failed to allocate memory for group descriptors\n");
        return -1;
    }
    ssize_t bytes_to_read = sizeof(struct ext2_group_desc) * ngroups;
    ssize_t bytes_read = read(fd_img, gd, bytes_to_read);
    if (bytes_read != bytes_to_read) {
        if (bytes_read == -1) perror("read GDT");
        else fprintf(stderr, "Error: Partial read for GDT. Expected %ld, got %ld\n", (long)bytes_to_read, (long)bytes_read);
        free(gd); gd = NULL; return -1;
    }
    return 0;
}
// 데이터 블록 읽기
ssize_t read_block_data(uint32_t block_num, void *buffer) {
    if (lseek(fd_img, (off_t)block_num * block_size, SEEK_SET) < 0) {
        perror("lseek block_data");
        return -1;
    }
    return read(fd_img, buffer, block_size);
}
// 아이노드 읽기
int read_inode(uint32_t ino, struct ext2_inode *inode_struct) {
    if (ino == 0) return -1;
    if (actual_inode_size == 0) { fprintf(stderr, "Error: actual_inode_size is not initialized.\n"); return -1; }
    uint32_t idx_in_group = (ino - 1) % sb.s_inodes_per_group;
    uint32_t group_no     = (ino - 1) / sb.s_inodes_per_group;
    if (gd == NULL) { fprintf(stderr, "Error: Group descriptors not loaded.\n"); return -1; }
    uint32_t inode_table_start_block = gd[group_no].bg_inode_table;
    off_t relative_offset_in_table = (off_t)idx_in_group * actual_inode_size;
    off_t actual_disk_offset = (off_t)inode_table_start_block * block_size + relative_offset_in_table;
    if (lseek(fd_img, actual_disk_offset, SEEK_SET) < 0) { perror("lseek inode"); return -1; }
    unsigned char *temp_inode_buffer = malloc(actual_inode_size);
    if (!temp_inode_buffer) { fprintf(stderr, "Error: Failed to allocate temp buffer for inode reading (size: %u)\n", actual_inode_size); return -1; }
    ssize_t bytes_actually_read = read(fd_img, temp_inode_buffer, actual_inode_size);
    if (bytes_actually_read == (ssize_t)actual_inode_size) {
        memcpy(inode_struct, temp_inode_buffer, sizeof(struct ext2_inode));
        free(temp_inode_buffer); return 0;
    } else {
        if (bytes_actually_read == -1) perror("read inode");
        else fprintf(stderr, "Error: Partial read for inode %u. Expected %u, got %ld\n", ino, actual_inode_size, (long)bytes_actually_read);
        free(temp_inode_buffer); return -1;
    }
}
// 링크드 리스트 뒤집기
struct dir_node* reverse_dir_list(struct dir_node* head) {
    struct dir_node *prev = NULL, *current = head, *next_node = NULL;
    while (current != NULL) { next_node = current->next; current->next = prev; prev = current; current = next_node; }
    return prev;
}
// 디렉토리 목록 빌드
int build_dir_list(uint32_t dir_ino, struct dir_node **head) {
    struct ext2_inode dir_inode_data;
    if (read_inode(dir_ino, &dir_inode_data) < 0) return -1;
    *head = NULL;
    uint8_t *block_buffer = malloc(block_size);
    if (!block_buffer) return -1;
    for (int i=0; i<12; i++) {
        if (!dir_inode_data.i_block[i]) continue;
        if (read_block_data(dir_inode_data.i_block[i], block_buffer) < (ssize_t)block_size) continue;
        uint32_t current_offset_in_block = 0;
        while (current_offset_in_block < block_size) {
            struct ext2_dir_entry_2 *entry = (struct ext2_dir_entry_2 *)(block_buffer + current_offset_in_block);
            if (entry->rec_len == 0 || current_offset_in_block + entry->rec_len > block_size) break; 
            if (entry->inode != 0 && entry->name_len > 0) {
                char name_buffer[MAX_PATH_LEN];
                uint8_t len_to_copy = entry->name_len < (MAX_PATH_LEN -1) ? entry->name_len : (MAX_PATH_LEN -1);
                memcpy(name_buffer, entry->name, len_to_copy); name_buffer[len_to_copy] = '\0';
                if (strcmp(name_buffer, ".") && strcmp(name_buffer, "..") && strcmp(name_buffer, "lost+found")) {
                    struct dir_node *new_node = malloc(sizeof(struct dir_node));
                    if (!new_node) { free(block_buffer); free_dir_list(*head); *head = NULL; return -1; }
                    strncpy(new_node->name, name_buffer, MAX_PATH_LEN -1); new_node->name[MAX_PATH_LEN -1] = '\0';
                    new_node->ino = entry->inode; new_node->next = *head; *head = new_node;
                }
            }
            current_offset_in_block += entry->rec_len;
        }
    }
    free(block_buffer); return 0;
}
// 링크드 리스트 해제
void free_dir_list(struct dir_node *head) {
    while (head) { struct dir_node *temp_node = head; head = head->next; free(temp_node); }
}
// 트리 순회 및 출력
void traverse_tree_recursive(uint32_t current_dir_ino, char* prefix_str, int opt_r, int opt_s, int opt_p) {
    struct dir_node *dir_list_head = NULL;
    if (build_dir_list(current_dir_ino, &dir_list_head) < 0) return;
    dir_list_head = reverse_dir_list(dir_list_head);
    struct dir_node *current_entry = dir_list_head;
    while (current_entry != NULL) {
        struct ext2_inode entry_inode_data;
        if (read_inode(current_entry->ino, &entry_inode_data) != 0) { current_entry = current_entry->next; continue; }
        if (((entry_inode_data.i_mode & 0xF000) == 0x4000)) tree_dir_count_global++;
        else if (((entry_inode_data.i_mode & 0xF000) == 0x8000) || ((entry_inode_data.i_mode & 0xF000) == 0xA000) ) tree_file_count_global++;
        printf("%s", prefix_str); 
        int is_last_child = (current_entry->next == NULL);
        printf("%s", is_last_child ? "└── " : "├── ");
        if (opt_p) { char perm_str[PERM_STR_LEN]; format_perm(entry_inode_data.i_mode, perm_str); printf("[%s] ", perm_str); }
        if (opt_s) { printf("[%u] ", entry_inode_data.i_size); }
        printf("%s\n", current_entry->name);
        if (((entry_inode_data.i_mode & 0xF000) == 0x4000) && opt_r) {
            char next_prefix[MAX_PATH_LEN * 4]; 
            snprintf(next_prefix, sizeof(next_prefix), "%s%s", prefix_str, is_last_child ? "    " : "│   ");
            traverse_tree_recursive(current_entry->ino, next_prefix, opt_r, opt_s, opt_p);
        }
        current_entry = current_entry->next;
    }
    free_dir_list(dir_list_head);
}

// 간단한 버전 : tree 명령어 사용법
void print_tree_usage_simple(void) {
    printf("Usage : tree <PATH> [OPTION]...\n");
}
// 좀 더 자세한 버전 : tree 명령어 사용법
void print_tree_usage_full(void) {
    printf("Usage :\n   > tree <PATH> [OPTION]... : display the directory structure if <PATH> is a directory\n");
    printf("      -r : display the directory structure recursively if <PATH> is a directory\n");
    printf("      -s : display the directory structure if <PATH> is a directory, including the size of each file\n");
    printf("      -p : display the directory structure if <PATH> is a directory, including the permissions of each directory and file\n");
}
// 간단한 버전 : print 명령어 사용법
void print_print_usage_simple(void) {
    printf("Usage : print <PATH> [OPTION]...\n");
}
// 좀 더 자세한 버전 : print 명령어 사용법
void print_print_usage_full(void) {
    printf("Usage :\n   > print <PATH> [OPTION]... : print the contents on the standard output if <PATH> is file\n");
    printf("      -n <line_number> : print only the first <line_number> lines of its contents on the standard output if <PATH> is file\n");
}

// cmd_tree
int cmd_tree(int argc, char **argv) {
    if (argc < 2) { // 경로 미입력
        print_tree_usage_full();
        printf("\n"); 
        return -1;
    }
    
    const char *path_arg = argv[1];
    int opt_r=0, opt_s=0, opt_p=0;

    if (path_arg[0] == '-' && strlen(path_arg) > 1) { // 첫 번째 인자가 옵션인 경우 (경로 누락 또는 순서 오류)
        printf("Error: <PATH> argument is missing or options are misplaced.\n");
        print_tree_usage_full();
        printf("\n");
        return -1;
    }

    for (int i = 2; i < argc; i++) {
        if (argv[i][0] == '-') {
            for (int j = 1; argv[i][j]; j++) {
                char c = argv[i][j];
                if (c=='r') opt_r=1;
                else if (c=='s') opt_s=1;
                else if (c=='p') opt_p=1;
                else { // 잘못된 옵션
                    printf("Error: tree: invalid option -- '%c'\n",c);
                    print_tree_usage_full(); 
                    printf("\n"); 
                    return -1;
                }
            }
        } else { // 옵션이 아닌 다른 인자가 온 경우
            printf("Error: tree: too many arguments or invalid argument format.\n");
            print_tree_usage_full();
            printf("\n"); 
            return -1;
        }
    }

    uint32_t start_inode_num;
    if (!strcmp(path_arg,".")) {
        start_inode_num = 2;
    } else if (find_inode_by_path(path_arg, &start_inode_num) < 0) {
        printf("Error: cannot access '%s': No such file or directory\n", path_arg);
        print_tree_usage_simple(); 
        printf("\n"); 
        return -1;
    }

    struct ext2_inode path_inode_data;
    if (read_inode(start_inode_num, &path_inode_data) < 0) {
        fprintf(stderr, "Error: cmd_tree cannot read start inode %u for path '%s'\n", start_inode_num, path_arg);
        printf("\n"); 
        return -1;
    }
    if (((path_inode_data.i_mode & 0xF000) != 0x4000)) { 
        printf("Error: '%s' is not a directory\n", path_arg); 
        print_tree_usage_simple(); 
        printf("\n"); 
        return -1;
    }

    tree_dir_count_global = 1; 
    tree_file_count_global = 0;

    printf("%s\n", path_arg); 
    traverse_tree_recursive(start_inode_num, "", opt_r, opt_s, opt_p);
    
    printf("\n"); 
    printf("%d directories, %d files\n", tree_dir_count_global, tree_file_count_global);
    printf("\n"); 
    
    return 0;
}

// cmd_print
int cmd_print(int argc, char **argv) {
    if (argc < 2) { // 경로 미입력
        print_print_usage_full();
        printf("\n");
        return -1;
    }

    const char* path_arg = argv[1];
    int max_lines = -1; 

    if (path_arg[0] == '-' && strlen(path_arg) > 1 ) { // 첫 번째 인자가 옵션인 경우
        printf("Error: <PATH> argument is missing or options are misplaced.\n");
        print_print_usage_full();
        printf("\n");
        return -1;
    }


    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i],"-n")) {
            if (i + 1 >= argc) {
                printf("print: option requires an argument -- 'n'\n");
                printf("\n"); 
                return -1;
            }
            max_lines = atoi(argv[++i]);
            if (max_lines < 0 ) { 
                printf("print: invalid non-negative number for -n: %s\n", argv[i-1]); 
                printf("\n");
                return -1;
            }
        } else { // 잘못된 옵션
            printf("Error: print: invalid option -- '%s'\n", argv[i]);
            print_print_usage_full(); 
            printf("\n");
            return -1;
        }
    }

    uint32_t file_ino;
    if (find_inode_by_path(path_arg, &file_ino) < 0) {
        printf("Error: cannot access '%s': No such file or directory\n", path_arg); 
        print_print_usage_simple(); 
        printf("\n");
        return -1;
    }

    struct ext2_inode file_inode_data;
    if (read_inode(file_ino, &file_inode_data) < 0) {
         fprintf(stderr, "Error: cmd_print cannot read inode %u for file '%s'\n", file_ino, path_arg);
         printf("\n");
        return -1;
    }

    if (((file_inode_data.i_mode & 0xF000) != 0x8000)) { // S_IFREG check
        printf("Error: '%s' is not a regular file\n", path_arg); 
        print_print_usage_simple(); 
        printf("\n");
        return -1;
    }

    uint8_t *block_buffer = malloc(block_size);
    if (!block_buffer) {
        fprintf(stderr, "Error: Failed to allocate block buffer in cmd_print\n");
        printf("\n");
        return -1;
    }

    int lines_printed = 0;
    uint64_t bytes_processed = 0;
    uint32_t file_actual_size = file_inode_data.i_size;
    int content_printed = 0; 

    for (int i=0; i<12 && (max_lines == -1 || lines_printed < max_lines) ; i++) { 
        if (!file_inode_data.i_block[i]) break;
        if (bytes_processed >= file_actual_size) break;

        ssize_t bytes_read_from_block = read_block_data(file_inode_data.i_block[i], block_buffer);
        if (bytes_read_from_block <= 0) {
            break;
        }

        uint64_t remaining_file_bytes = file_actual_size - bytes_processed;
        ssize_t bytes_to_print_this_block = bytes_read_from_block;
        if ((uint64_t)bytes_to_print_this_block > remaining_file_bytes) {
            bytes_to_print_this_block = (ssize_t)remaining_file_bytes;
        }

        for (ssize_t j=0; j < bytes_to_print_this_block ; j++) {
            if (max_lines != -1 && lines_printed >= max_lines) {
                 if (block_buffer[j] == '\n' && lines_printed == max_lines -1 && max_lines > 0) {
                 } else if (lines_printed >= max_lines) {
                     goto end_char_loop_print; 
                 }
            }
            
            putchar(block_buffer[j]);
            content_printed = 1;

            if (block_buffer[j] == '\n') {
                lines_printed++;
            }
        }
    end_char_loop_print:;
        bytes_processed += bytes_to_print_this_block; 
        if (max_lines != -1 && lines_printed >= max_lines) break;
    }
    
    if(content_printed || max_lines == 0) { 
         printf("\n");
    } else if (file_actual_size == 0 && max_lines == -1) { 
         printf("\n");
    }
    
    free(block_buffer);
    return 0;
}

// cmd_help
int cmd_help(int argc, char **argv) {
    if (argc == 1) { // "help"만 입력된 경우
        print_tree_usage_full();   
        print_print_usage_full();   
        printf("   > help [COMMAND] : show commands for program\n"); 
        printf("      [COMMAND] : tree, print\n"); 
        printf("   > exit : exit program\n");
    } else if (argc == 2) { // "help <COMMAND>" 형태로 입력된 경우
        if (!strcmp(argv[1], "tree")) {
            print_tree_usage_full();
        } else if (!strcmp(argv[1], "print")) {
            print_print_usage_full();
        } else if (!strcmp(argv[1], "help")) {
            printf("   > help [COMMAND] : show commands for program\n");
            printf("      [COMMAND] : tree, print\n");
        } else if (!strcmp(argv[1], "exit")) {
            printf("   > exit : exit program\n");
        }
        else { // 알 수 없는 COMMAND 인 경우
            printf("Error: Unknown command '%s' for help.\n", argv[1]);
            // 전체 도움말을 보여주는 것이 좋을 수 있음
            print_tree_usage_full();
            print_print_usage_full();
            printf("   > help [COMMAND] : show commands for program\n");
            printf("      [COMMAND] : tree, print\n");
            printf("   > exit : exit program\n");
        }
    } else { // 인자가 너무 많은 경우 (예: "help tree print")
        printf("Error: Too many arguments for help command.\n");
        printf("Usage : help [COMMAND]\n");
        printf("      [COMMAND] : tree, print, help, exit\n");
    }
    printf("\n"); // 모든 help 출력 후 빈 줄 추가
    return 0;
}

// find inode by path
int find_inode_by_path(const char *path, uint32_t *res_ino) {
    char temp_path[MAX_PATH_LEN];
    strncpy(temp_path, path, MAX_PATH_LEN -1);
    temp_path[MAX_PATH_LEN-1] = '\0';

    uint32_t current_inode_num = 2; 
    struct ext2_inode current_inode_data;

    if (strcmp(temp_path, "/") == 0 || strcmp(temp_path, ".") == 0) {
        *res_ino = 2;
        return 0;
    }
    
    char *token = strtok(temp_path, "/");
    if (token == NULL && path[0] == '/' && path[1] == '\0') { 
         *res_ino = 2;
         return 0;
    }
    if (token == NULL) { 
        return -1; 
    }

    while (token != NULL) {
        if (read_inode(current_inode_num, &current_inode_data) < 0) {
            return -1;
        }
        if (((current_inode_data.i_mode & 0xF000) != 0x4000)) {
            return -1; 
        }

        struct dir_node *dir_list_head;
        if (build_dir_list(current_inode_num, &dir_list_head) < 0) {
            return -1;
        }

        struct dir_node *current_entry = dir_list_head;
        int found_in_dir = 0;
        uint32_t next_inode_num = 0;

        while (current_entry != NULL) {
            if (strcmp(current_entry->name, token) == 0) {
                next_inode_num = current_entry->ino;
                found_in_dir = 1;
                break;
            }
            current_entry = current_entry->next;
        }
        free_dir_list(dir_list_head);

        if (!found_in_dir) {
            return -1; 
        }
        current_inode_num = next_inode_num;
        token = strtok(NULL, "/");
    }
    *res_ino = current_inode_num;
    return 0;
}

// main
int main(int argc, char **argv) {
    if (argc != 2) {
        print_program_usage(); 
        printf("\n"); 
        return EXIT_FAILURE;
    }

    fd_img = open(argv[1], O_RDONLY);
    if (fd_img < 0) {
        perror("open image file");
        printf("\n"); 
        return EXIT_FAILURE;
    }

    if (read_superblock() < 0) {
        // 오류 메시지는 read_superblock 내부 또는 여기서 추가 (현재는 내부에서 출력)
        printf("\n");
        close(fd_img);
        return EXIT_FAILURE;
    }

    if (read_group_desc() < 0) {
        // 오류 메시지는 read_group_desc 내부 또는 여기서 추가
        printf("\n");
        close(fd_img);
        return EXIT_FAILURE;
    }

    char *line_buffer = NULL;
    size_t line_buffer_len = 0;
    char *argv_tokens[MAX_TOKENS];
    int num_tokens;

    while (1) {
        print_prompt();
        ssize_t nread = getline(&line_buffer, &line_buffer_len, stdin);
        if (nread == -1) {
            if (feof(stdin)) {
                printf("\n"); 
            } else {
                perror("getline");
            }
            break;
        }
        if (nread > 0 && line_buffer[nread - 1] == '\n') {
            line_buffer[nread - 1] = '\0';
        }

        num_tokens = tokenize_line(line_buffer, argv_tokens);
        if (num_tokens == 0) {
            continue;
        }

        if (!strcmp(argv_tokens[0], "tree"))  cmd_tree(num_tokens, argv_tokens);
        else if (!strcmp(argv_tokens[0], "print")) cmd_print(num_tokens, argv_tokens);
        else if (!strcmp(argv_tokens[0], "help"))  cmd_help(num_tokens, argv_tokens);
        else if (!strcmp(argv_tokens[0], "exit"))  break;
        else { 
            cmd_help(0, NULL); // 알 수 없는 명령어 시 help 전체 출력
        }
    }

    free(line_buffer);
    if (gd) free(gd);
    close(fd_img);
    return EXIT_SUCCESS;
}


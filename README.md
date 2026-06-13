# Linux System Programming Tools

> Linux 시스템 콜과 파일 시스템 구조를 다룬 C 기반 CLI 실습 프로젝트입니다.

## Portfolio Focus

이 저장소는 Linux 환경에서 **파일, 디렉터리, 파일 시스템 메타데이터를 직접 다루는 저수준 프로그래밍 경험**을 보여줍니다. 단순 알고리즘 풀이보다 실제 OS API와 파일 시스템 구조를 읽고 구현한 과제에 가깝습니다.

## Tools

| Folder | Tool | What It Demonstrates |
| --- | --- | --- |
| `projects/ssu-cleanup` | File cleanup utility | 경로 탐색, 파일 상태 조회, 정리 대상 처리 |
| `projects/ssu-ext2` | ext2 inspection utility | superblock, group descriptor, inode, directory entry 해석 |

## Technical Highlights

- `stat`, directory traversal, file descriptor 등 Linux 파일 시스템 API를 활용했습니다.
- ext2 구조체와 offset 계산을 바탕으로 raw metadata를 사람이 읽을 수 있는 정보로 변환했습니다.
- 과제별 `Makefile`을 유지해 CLI 프로그램 빌드 흐름을 확인할 수 있게 했습니다.
- 오류 상황과 입력 조건을 고려하며 시스템 프로그래밍 코드의 경계 조건을 다뤘습니다.

## Repository Structure

```text
projects/
  ssu-cleanup/
    Makefile
    ssu_cleanup.c
  ssu-ext2/
    Makefile
    ssu_ext2.c
```

## How to Build

```bash
cd projects/ssu-cleanup
make

cd ../ssu-ext2
make
```

Linux 기준 실습 코드입니다. macOS에서도 일부 컴파일은 가능할 수 있지만, 파일 시스템 관련 동작은 Linux 환경에서 확인하는 것이 안전합니다.

## Public Release Notes

- 과제 명세와 제출 문서는 제외했습니다.
- 공식 해설 코드와 무관하게 제출물 소스만 공개용으로 정리했습니다.
- 빌드 산출물과 시스템 파일은 포함하지 않았습니다.

## Retrospective

시스템 프로그래밍은 코드가 짧아 보여도 실행 환경의 영향을 크게 받았습니다. 특히 ext2 과제는 구조체 하나의 크기나 offset 계산이 틀리면 전체 해석 결과가 어긋나서, 작은 출력 단위로 검증하며 디버깅하는 방식이 중요했습니다.

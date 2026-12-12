#include "sys.h"

#define LAB9_TEST 1

int main()
{
#if LAB9_TEST == 1
    char path[] = "./test_1";
    char *argv[] = {path + 2, "111", "222", "333", 0};
#else
    char path[] = "./test_0";
    path[sizeof(path) - 2] = '0' + LAB9_TEST;
    char *argv[] = {path + 2, 0};
#endif

	char str_1[] = "initcode: fork fail!\n";
	char str_2[] = "\n======== test start  ========\n\n";
	char str_3[] = "\n======== test sucess ========\n";
	char str_4[] = "\n======== test fail   ========\n";
	char str_5[] = "initcode: exec fail!\n";

	int ret, pid = syscall(SYS_fork);

	if (pid < 0) {
		syscall(SYS_write, 1, sizeof(str_1) - 1, str_1);
	} else if (pid == 0) {
		syscall(SYS_write, 1, 4, "run ");
		syscall(SYS_write, 1, sizeof(path) - 1, path);
		for (int i = 0; argv[i] != 0; i++) {
			syscall(SYS_write, 1, 1, " ");
			int len = 0;
			while (argv[i][len])
				len++;
			syscall(SYS_write, 1, len, argv[i]);
		}
		syscall(SYS_write, 1, 1, "\n");
		syscall(SYS_write, 1, sizeof(str_2) - 1, str_2);
		ret = (int)syscall(SYS_exec, path, argv);
		if (ret != 0) {
			syscall(SYS_write, 1, sizeof(str_5) - 1, str_5);
			syscall(SYS_exit, 1);
		}
	} else {
		unsigned int exit_state = 1;
		syscall(SYS_wait, &exit_state);
		if (exit_state == 0)
			syscall(SYS_write, 1, sizeof(str_3) - 1, str_3);
		else
			syscall(SYS_write, 1, sizeof(str_4) - 1, str_4);
	}

	while(1);

	return 0;
}

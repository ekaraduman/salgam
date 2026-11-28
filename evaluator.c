#include <stdio.h>
#include "evaluator.h"

// evaluate the line. Currently only prints out the captured line.
int evaluate_line(const char *line) {
    fprintf(stdout, "Şalgam captured error line: %s\n", line);
    return 0;
}

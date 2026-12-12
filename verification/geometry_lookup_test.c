#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "led_geometry.h"

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *csv = fopen(argv[1], "r");
    assert(csv);
    char header[128];
    assert(fgets(header, sizeof(header), csv));
    unsigned address, x, y;
    hc_led_geometry_point_t point;
    hc_led_geometry_point_t baseline[888];
    size_t count = 0;
    while (fscanf(csv, "%u,%u,%u", &address, &x, &y) == 3) {
        assert(count < 888 && address == count);
        assert(x <= UINT16_MAX && y <= UINT16_MAX);
        baseline[count++] = (hc_led_geometry_point_t){(uint16_t)x, (uint16_t)y};
    }
    assert(feof(csv) && count == 888);
    fclose(csv);
    for (size_t i = 0; i < 888; ++i) {
        const size_t source = i >= 804 && i <= 815 ? 1619 - i : i;
        assert(hc_led_geometry_get_position(i, &point) == ESP_OK);
        assert(point.x10 == baseline[source].x10 && point.y10 == baseline[source].y10);
        point.x10 = UINT16_MAX;
        point.y10 = UINT16_MAX;
        assert(hc_led_geometry_get_position(i, NULL) == ESP_ERR_INVALID_ARG);
        assert(hc_led_geometry_get_position(i, &point) == ESP_OK);
        assert(point.x10 == baseline[source].x10 && point.y10 == baseline[source].y10);
    }
    const size_t invalid[] = {888, 889, UINT16_MAX, SIZE_MAX};
    for (size_t i = 0; i < sizeof(invalid)/sizeof(invalid[0]); ++i) {
        point = (hc_led_geometry_point_t){123, 456};
        assert(hc_led_geometry_get_position(invalid[i], &point) == ESP_ERR_INVALID_ARG);
        assert(point.x10 == 123 && point.y10 == 456);
        assert(hc_led_geometry_get_position(invalid[i], NULL) == ESP_ERR_INVALID_ARG);
    }
    puts("PASS: 876 unchanged coordinates + 12 reversed segment 68 coordinates; 888 lookups, 888 NULL lookups, 888 repeat lookups, 4 invalid addresses with/without output");
    return 0;
}

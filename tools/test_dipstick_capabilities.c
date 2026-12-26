#include "../main/dipstick_service.h"

#include <stdio.h>
#include <string.h>

int main(void)
{
  static const char response[] =
    "dtapi caps\r\n"
    "DTAPI/1 CAPS\r\n"
    "N,DipStick\r\n"
    "S,1,3,0,3700000,2,865,1500000,31000000\r\n"
    "F,scan,tune,calibration,cable,coax,results,config,chart,advanced,loss,filter,choke,sd_files,sd_info\r\n"
    "B,0,1800000,2000000,0,160m\r\n"
    "B,1,3500000,3900000,0,80m\r\n"
    "B,2,5330500,5406500,0,60m\r\n"
    "B,3,7000000,7200000,0,40m\r\n"
    "B,4,10100000,10150000,0,30m\r\n"
    "B,5,14000000,14350000,0,20m\r\n"
    "B,6,18068000,18168000,0,17m\r\n"
    "B,7,21000000,21450000,0,15m\r\n"
    "B,8,24890000,24990000,0,12m\r\n"
    "B,9,28000000,29700000,0,10m\r\n"
    "B,10,50000000,54000000,1,6m\r\n"
    "B,11,144000000,148000000,1,2m\r\n"
    "B,12,222000000,225000000,1,1.25m\r\n"
    "B,13,420000000,440000000,1,70cm\r\n"
    "B,14,902000000,928000000,2,33cm\r\n"
    "B,15,1240000000,1300000000,-1,23cm\r\n"
    "B,16,433050000,434790000,1,LoRa 433\r\n"
    "B,17,863000000,870000000,2,LoRa 868\r\n"
    "B,18,902000000,928000000,2,LoRa 915\r\n"
    "B,19,118000000,137000000,1,Airband\r\n"
    "B,20,151820000,154600000,1,MURS\r\n"
    "B,21,156000000,162025000,1,Marine\r\n"
    "B,22,462550000,467725000,1,GMRS/FRS\r\n"
    "B,23,26965000,27405000,0,CB\r\n"
    "M,0,BAND\r\n"
    "M,1,CW\r\n"
    "M,2,DIGITAL\r\n"
    "M,3,SSB\r\n"
    "M,4,AM\r\n"
    "M,5,FM\r\n"
    "R,1,R1\r\n"
    "R,2,R2\r\n"
    "R,3,R3\r\n"
    "A,swr,SWR Chart\r\n"
    "A,smith,Smith chart\r\n"
    "A,rx,R + jX chart\r\n"
    "A,coax,Coax Test\r\n"
    "A,loss,Loss / Gain\r\n"
    "A,filter,Filter Check\r\n"
    "A,choke,Choke Check\r\n"
    "END\r\n";
  dipstick_capabilities_t capabilities;
  int result = dipstick_service_parse_capabilities(response, &capabilities);
  if (result != DIPSTICK_OK) {
    fprintf(stderr, "capabilities parser returned %d\n", result);
    return 1;
  }
  if (strcmp(capabilities.name, "DipStick") != 0 ||
      capabilities.band_count != 24 || capabilities.mode_count != 6 ||
      capabilities.region_count != DIPSTICK_MAX_REGIONS ||
      capabilities.features != DIPSTICK_FEATURE_ALL ||
      (capabilities.features & DIPSTICK_FEATURE_LOSS) == 0 ||
      (capabilities.features & DIPSTICK_FEATURE_SD_FILES) == 0 ||
      (capabilities.features & DIPSTICK_FEATURE_SD_INFO) == 0 ||
      capabilities.band_id != 1 || capabilities.region_id != 3 ||
      capabilities.mode_id != 0 || capabilities.advanced_count != 7 ||
      strcmp(capabilities.advanced[0].id, "swr") != 0 ||
      strcmp(capabilities.advanced[0].name, "SWR Chart") != 0 ||
      strcmp(capabilities.advanced[6].id, "choke") != 0) {
    fputs("capabilities parser returned unexpected data\n", stderr);
    return 1;
  }
  static const char legacy_response[] =
    "DTAPI/1 CAPS\r\n"
    "S,0,1,0,7100000,0,0,0,0\r\n"
    "B,0,7000000,7200000,0,40m\r\n"
    "M,0,BAND\r\n"
    "R,1,R1\r\n"
    "R,2,R2\r\n"
    "R,3,R3\r\n"
    "END\r\n";
  result = dipstick_service_parse_capabilities(legacy_response, &capabilities);
  if (result != DIPSTICK_OK || capabilities.features != DIPSTICK_FEATURE_LEGACY ||
      (capabilities.features & DIPSTICK_FEATURE_SD_FILES) != 0 ||
      capabilities.advanced_count != 0) {
    fputs("legacy capabilities fallback was not preserved\n", stderr);
    return 1;
  }
  return 0;
}
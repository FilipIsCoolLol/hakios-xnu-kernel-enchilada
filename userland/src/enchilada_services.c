/* Native startup service for the matching Enchilada kernel. No raw MMIO from
 * userspace. */
#include <errno.h>
#include <notify.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
static int number(const char *key) {
  int v = -9999;
  size_t n = sizeof v;
  if (sysctlbyname(key, &v, &n, NULL, 0))
    return -9999;
  return v;
}
static int enable(const char *key) {
  int one = 1;
  return sysctlbyname(key, NULL, NULL, &one, sizeof one);
}
/* Publish only complete, debounced kernel positions. State zero means not yet known. */
static void slider_publish(void) {
  static int token = -1, previous = -1;
  int position = number("kern.hakios.alert_slider");
  if (position < 0 || position > 2 || position == previous) return;
  if (token < 0 && notify_register_check("com.hakios.alert-slider", &token) != NOTIFY_STATUS_OK) {
    token = -1; return;
  }
  if (notify_set_state(token, (uint64_t)position + 1) != NOTIFY_STATUS_OK ||
      notify_post("com.hakios.alert-slider") != NOTIFY_STATUS_OK) return;
  previous = position;
  fprintf(stderr, "hakios: slider: published position=%d\n", position);
}
int main(void) {
  int log = open("/private/var/hakios/charging-audio.log",
                 O_WRONLY | O_CREAT | O_APPEND, 0600);
  int charging = enable("kern.hakios.smb2_control"), charge_error = errno;
  int audio = enable("kern.hakios.adsp845_start"), audio_error = errno;
  FILE *out = log >= 0 ? fdopen(log, "a") : stderr;
  if (!out) {
    close(log);
    out = stderr;
  }
  setvbuf(out, NULL, _IOLBF, 0);
  char line[768];
  snprintf(line, sizeof line,
           "%lld enchilada-hardware: uid=%ld SMB2 enable=%d errno=%d; "
           "SDM845 playback start=%d errno=%d\n",
           (long long)time(NULL), (long)geteuid(), charging,
           charging ? charge_error : 0, audio, audio ? audio_error : 0);
  fputs(line, out);
  if (out != stderr) fputs(line, stderr);
  for (;;) {
    snprintf(line, sizeof line,
             "%lld enchilada-hardware: charger policy=%d state=%d USB=%d "
             "input=%d mA requested=%d mA apsd_status=%d apsd_result=%d path=%d enable=%d cfg2=%d; battery=%d%% %d mV "
             "net=%d mA temp=%d mC samples=%d gauge_errors=%d; "
             "spmi_reads_failed=%d writes_failed=%d last_write=%d status=%d; "
             "audio state=%d step=%d amp=%d fault=%d\n",
             (long long)time(NULL), number("kern.hakios.smb2_policy_state"),
             number("kern.hakios.smb2_charge_state"),
             number("kern.hakios.smb2_usb_online"),
             number("kern.hakios.smb2_input_limit_ma"),
             number("kern.hakios.smb2_requested_input_ma"),
             number("kern.hakios.smb2_apsd_status"),
             number("kern.hakios.smb2_apsd_result"),
             number("kern.hakios.smb2_power_path"),
             number("kern.hakios.smb2_charge_enable"),
             number("kern.hakios.smb2_charge_cfg2"),
             number("kern.hakios.bq27xxx_soc_percent"),
             number("kern.hakios.bq27xxx_voltage_mv"),
             number("kern.hakios.bq27xxx_average_current_ma"),
             number("kern.hakios.bq27xxx_temperature_millic"),
             number("kern.hakios.bq27xxx_sample_count"),
             number("kern.hakios.bq27xxx_error_count"),
             number("kern.hakios.smb2_read_errors"),
             number("kern.hakios.smb2_write_errors"),
             number("kern.hakios.smb2_last_write_address"),
             number("kern.hakios.smb2_last_write_status"),
             number("kern.hakios.adsp845_state"),
             number("kern.hakios.adsp845_step"),
             number("kern.hakios.adsp845_amp_on"),
             number("kern.hakios.adsp845_amp_fault"));
    fputs(line, out);
    if (out != stderr) fputs(line, stderr);
    for (unsigned i = 0; i < 80; ++i) { slider_publish(); usleep(250000); }
  }
}

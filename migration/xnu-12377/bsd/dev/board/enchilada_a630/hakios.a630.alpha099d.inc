/*
 * HakiOS Enchilada Adreno 630, Alpha 0.9.9D, Stage 18D.
 *
 * Renders a large, original red apple-fruit silhouette at native Enchilada
 * panel resolution. The target is first cleared to opaque black, then filled
 * with 1,016 horizontal red spans using the already hardware-verified A630
 * solid-color 2D blitter path from Stages 18B and 18C.
 *
 * This is a static, one-shot rendering test. It does not animate, initialize
 * the GMU, reload firmware, change the Enchilada chip profile, use unknown
 * GPU packets, or expose a user-space GPU service. It verifies the known
 * rectangle-fill path, bounded CP-ring batches, color/cache flush events,
 * target readback, and the existing framebuffer handoff.
 */
#ifndef HAKIOS_A630_ALPHA099D_INC
#define HAKIOS_A630_ALPHA099D_INC

#define A630_A099D_SPAN_COUNT               1016u
#define A630_A099D_DRAW_CALLS               (1u + A630_A099D_SPAN_COUNT)
#define A630_A099D_BLITS_PER_BATCH          96u
#define A630_A099D_WORDS_PER_DRAW           31u
#define A630_A099D_BATCH_OVERHEAD_WORDS     15u
#define A630_A099D_BATCH_WORD_BUDGET        ((A630_A099D_BLITS_PER_BATCH * A630_A099D_WORDS_PER_DRAW) + \
                                             A630_A099D_BATCH_OVERHEAD_WORDS)
#define A630_A099D_ICON_ORIGIN_X            ((A630_A099B_TARGET_WIDTH - 864u) / 2u)
#define A630_A099D_ICON_ORIGIN_Y            ((A630_A099B_TARGET_HEIGHT - 936u) / 2u)
#define A630_A099D_ICON_WIDTH                864u
#define A630_A099D_ICON_HEIGHT               936u
#define A630_A099D_DEFAULT_HOLD_FRAMES       180u
#define A630_A099D_MAX_HOLD_FRAMES           180u
#define A630_A099D_EXPECTED_RED_B             0u
#define A630_A099D_EXPECTED_RED_G             0u
#define A630_A099D_EXPECTED_RED_R           255u
#define A630_A099D_EXPECTED_ALPHA           255u
#define A630_A099D_CLEAR_SAMPLES            8u
#define A630_A099D_EXPECTED_CHECKS           (3u * A630_A099D_SPAN_COUNT + A630_A099D_CLEAR_SAMPLES)

_Static_assert(A630_A099D_ICON_WIDTH <= A630_A099B_TARGET_WIDTH,
    "Stage 18D icon canvas must fit the Enchilada target");
_Static_assert(A630_A099D_ICON_HEIGHT <= A630_A099B_TARGET_HEIGHT,
    "Stage 18D icon canvas must fit the Enchilada target");
_Static_assert(A630_A099D_BATCH_WORD_BUDGET < (A630_A097_GPU_RING_WORDS / 2u),
    "Stage 18D PM4 batch must stay below half of the CP ring");
_Static_assert(((A630_A099D_DRAW_CALLS + A630_A099D_BLITS_PER_BATCH - 1u) /
    A630_A099D_BLITS_PER_BATCH) == 11u,
    "Stage 18D must use eleven bounded CP-ring batches");

struct a630_a099d_span {
    uint16_t y;
    uint16_t left;
    uint16_t right;
};

static const struct a630_a099d_span a630_a099d_spans[A630_A099D_SPAN_COUNT] = {
    { 47u, 490u, 493u },
    { 47u, 705u, 733u },
    { 48u, 485u, 498u },
    { 48u, 695u, 742u },
    { 49u, 481u, 502u },
    { 49u, 686u, 751u },
    { 50u, 479u, 503u },
    { 50u, 677u, 761u },
    { 51u, 478u, 506u },
    { 51u, 668u, 765u },
    { 52u, 476u, 507u },
    { 52u, 664u, 770u },
    { 53u, 474u, 509u },
    { 53u, 659u, 779u },
    { 54u, 473u, 510u },
    { 54u, 655u, 782u },
    { 55u, 471u, 511u },
    { 55u, 650u, 786u },
    { 56u, 470u, 511u },
    { 56u, 646u, 789u },
    { 57u, 469u, 512u },
    { 57u, 641u, 793u },
    { 58u, 468u, 513u },
    { 58u, 637u, 798u },
    { 59u, 467u, 514u },
    { 59u, 632u, 797u },
    { 60u, 466u, 514u },
    { 60u, 629u, 797u },
    { 61u, 466u, 515u },
    { 61u, 626u, 796u },
    { 62u, 465u, 516u },
    { 62u, 623u, 796u },
    { 63u, 464u, 515u },
    { 63u, 620u, 795u },
    { 64u, 463u, 514u },
    { 64u, 617u, 795u },
    { 65u, 463u, 513u },
    { 65u, 614u, 794u },
    { 66u, 462u, 512u },
    { 66u, 611u, 793u },
    { 67u, 461u, 511u },
    { 67u, 609u, 793u },
    { 68u, 460u, 511u },
    { 68u, 606u, 792u },
    { 69u, 459u, 510u },
    { 69u, 604u, 792u },
    { 70u, 459u, 510u },
    { 70u, 602u, 791u },
    { 71u, 458u, 509u },
    { 71u, 599u, 791u },
    { 72u, 457u, 508u },
    { 72u, 597u, 790u },
    { 73u, 456u, 508u },
    { 73u, 595u, 790u },
    { 74u, 456u, 507u },
    { 74u, 593u, 789u },
    { 75u, 455u, 507u },
    { 75u, 590u, 789u },
    { 76u, 455u, 506u },
    { 76u, 588u, 788u },
    { 77u, 454u, 505u },
    { 77u, 586u, 788u },
    { 78u, 453u, 504u },
    { 78u, 584u, 787u },
    { 79u, 453u, 504u },
    { 79u, 582u, 787u },
    { 80u, 452u, 503u },
    { 80u, 580u, 786u },
    { 81u, 452u, 502u },
    { 81u, 578u, 785u },
    { 82u, 451u, 502u },
    { 82u, 576u, 785u },
    { 83u, 450u, 501u },
    { 83u, 574u, 784u },
    { 84u, 450u, 501u },
    { 84u, 572u, 784u },
    { 85u, 449u, 500u },
    { 85u, 570u, 783u },
    { 86u, 449u, 499u },
    { 86u, 568u, 783u },
    { 87u, 448u, 499u },
    { 87u, 567u, 782u },
    { 88u, 448u, 498u },
    { 88u, 565u, 781u },
    { 89u, 447u, 498u },
    { 89u, 563u, 781u },
    { 90u, 447u, 497u },
    { 90u, 561u, 780u },
    { 91u, 446u, 496u },
    { 91u, 560u, 779u },
    { 92u, 446u, 496u },
    { 92u, 558u, 778u },
    { 93u, 445u, 495u },
    { 93u, 557u, 778u },
    { 94u, 445u, 495u },
    { 94u, 555u, 777u },
    { 95u, 444u, 494u },
    { 95u, 553u, 776u },
    { 96u, 444u, 493u },
    { 96u, 552u, 775u },
    { 97u, 443u, 493u },
    { 97u, 550u, 774u },
    { 98u, 443u, 492u },
    { 98u, 549u, 774u },
    { 99u, 442u, 492u },
    { 99u, 547u, 773u },
    { 100u, 442u, 492u },
    { 100u, 545u, 772u },
    { 101u, 441u, 491u },
    { 101u, 544u, 771u },
    { 102u, 441u, 491u },
    { 102u, 542u, 771u },
    { 103u, 440u, 490u },
    { 103u, 541u, 770u },
    { 104u, 440u, 490u },
    { 104u, 539u, 769u },
    { 105u, 439u, 490u },
    { 105u, 538u, 768u },
    { 106u, 439u, 489u },
    { 106u, 537u, 768u },
    { 107u, 438u, 489u },
    { 107u, 536u, 767u },
    { 108u, 438u, 488u },
    { 108u, 534u, 766u },
    { 109u, 437u, 488u },
    { 109u, 533u, 765u },
    { 110u, 437u, 488u },
    { 110u, 532u, 764u },
    { 111u, 437u, 487u },
    { 111u, 531u, 763u },
    { 112u, 436u, 487u },
    { 112u, 529u, 762u },
    { 113u, 436u, 487u },
    { 113u, 528u, 761u },
    { 114u, 436u, 486u },
    { 114u, 527u, 760u },
    { 115u, 435u, 486u },
    { 115u, 525u, 759u },
    { 116u, 435u, 486u },
    { 116u, 524u, 758u },
    { 117u, 434u, 485u },
    { 117u, 523u, 758u },
    { 118u, 434u, 485u },
    { 118u, 522u, 757u },
    { 119u, 434u, 484u },
    { 119u, 521u, 756u },
    { 120u, 434u, 484u },
    { 120u, 519u, 755u },
    { 121u, 433u, 484u },
    { 121u, 518u, 754u },
    { 122u, 433u, 484u },
    { 122u, 517u, 753u },
    { 123u, 433u, 483u },
    { 123u, 516u, 752u },
    { 124u, 433u, 483u },
    { 124u, 514u, 751u },
    { 125u, 432u, 483u },
    { 125u, 513u, 750u },
    { 126u, 432u, 483u },
    { 126u, 512u, 749u },
    { 127u, 432u, 482u },
    { 127u, 510u, 748u },
    { 128u, 431u, 482u },
    { 128u, 509u, 747u },
    { 129u, 431u, 481u },
    { 129u, 508u, 746u },
    { 130u, 431u, 481u },
    { 130u, 507u, 745u },
    { 131u, 430u, 481u },
    { 131u, 506u, 744u },
    { 132u, 430u, 481u },
    { 132u, 505u, 743u },
    { 133u, 429u, 480u },
    { 133u, 504u, 741u },
    { 134u, 429u, 480u },
    { 134u, 503u, 740u },
    { 135u, 429u, 480u },
    { 135u, 502u, 738u },
    { 136u, 429u, 480u },
    { 136u, 501u, 737u },
    { 137u, 429u, 480u },
    { 137u, 500u, 736u },
    { 138u, 428u, 479u },
    { 138u, 499u, 735u },
    { 139u, 428u, 479u },
    { 139u, 498u, 734u },
    { 140u, 258u, 286u },
    { 140u, 428u, 479u },
    { 140u, 497u, 733u },
    { 141u, 247u, 296u },
    { 141u, 428u, 479u },
    { 141u, 496u, 732u },
    { 142u, 241u, 302u },
    { 142u, 428u, 479u },
    { 142u, 495u, 731u },
    { 143u, 236u, 307u },
    { 143u, 427u, 478u },
    { 143u, 494u, 730u },
    { 144u, 230u, 313u },
    { 144u, 427u, 478u },
    { 144u, 493u, 728u },
    { 145u, 225u, 318u },
    { 145u, 427u, 478u },
    { 145u, 492u, 727u },
    { 146u, 219u, 323u },
    { 146u, 427u, 478u },
    { 146u, 491u, 725u },
    { 147u, 217u, 325u },
    { 147u, 427u, 478u },
    { 147u, 490u, 724u },
    { 148u, 214u, 328u },
    { 148u, 427u, 478u },
    { 148u, 489u, 723u },
    { 149u, 208u, 334u },
    { 149u, 426u, 478u },
    { 149u, 488u, 721u },
    { 150u, 206u, 336u },
    { 150u, 426u, 478u },
    { 150u, 487u, 720u },
    { 151u, 203u, 339u },
    { 151u, 426u, 478u },
    { 151u, 486u, 718u },
    { 152u, 200u, 344u },
    { 152u, 426u, 478u },
    { 152u, 485u, 717u },
    { 153u, 197u, 346u },
    { 153u, 426u, 478u },
    { 153u, 484u, 715u },
    { 154u, 194u, 349u },
    { 154u, 425u, 477u },
    { 154u, 483u, 714u },
    { 155u, 191u, 351u },
    { 155u, 425u, 477u },
    { 155u, 482u, 712u },
    { 156u, 189u, 354u },
    { 156u, 425u, 477u },
    { 156u, 481u, 711u },
    { 157u, 186u, 356u },
    { 157u, 425u, 477u },
    { 157u, 480u, 709u },
    { 158u, 184u, 359u },
    { 158u, 425u, 477u },
    { 158u, 480u, 708u },
    { 159u, 182u, 360u },
    { 159u, 425u, 477u },
    { 159u, 479u, 706u },
    { 160u, 181u, 362u },
    { 160u, 424u, 476u },
    { 160u, 478u, 705u },
    { 161u, 179u, 363u },
    { 161u, 424u, 703u },
    { 162u, 176u, 365u },
    { 162u, 424u, 702u },
    { 163u, 173u, 368u },
    { 163u, 424u, 700u },
    { 164u, 171u, 370u },
    { 164u, 424u, 698u },
    { 165u, 169u, 371u },
    { 165u, 423u, 696u },
    { 166u, 167u, 373u },
    { 166u, 423u, 697u },
    { 167u, 165u, 375u },
    { 167u, 423u, 699u },
    { 168u, 164u, 377u },
    { 168u, 423u, 700u },
    { 169u, 162u, 379u },
    { 169u, 423u, 702u },
    { 170u, 161u, 380u },
    { 170u, 423u, 703u },
    { 171u, 159u, 382u },
    { 171u, 423u, 705u },
    { 172u, 158u, 383u },
    { 172u, 423u, 706u },
    { 173u, 156u, 385u },
    { 173u, 423u, 708u },
    { 174u, 154u, 386u },
    { 174u, 423u, 710u },
    { 175u, 153u, 387u },
    { 175u, 423u, 711u },
    { 176u, 151u, 389u },
    { 176u, 423u, 713u },
    { 177u, 150u, 390u },
    { 177u, 423u, 714u },
    { 178u, 149u, 391u },
    { 178u, 423u, 715u },
    { 179u, 147u, 393u },
    { 179u, 423u, 717u },
    { 180u, 146u, 394u },
    { 180u, 423u, 718u },
    { 181u, 144u, 395u },
    { 181u, 423u, 720u },
    { 182u, 143u, 397u },
    { 182u, 422u, 721u },
    { 183u, 141u, 398u },
    { 183u, 422u, 723u },
    { 184u, 140u, 399u },
    { 184u, 422u, 724u },
    { 185u, 139u, 400u },
    { 185u, 422u, 725u },
    { 186u, 137u, 401u },
    { 186u, 422u, 727u },
    { 187u, 136u, 402u },
    { 187u, 422u, 728u },
    { 188u, 135u, 403u },
    { 188u, 422u, 729u },
    { 189u, 134u, 405u },
    { 189u, 422u, 730u },
    { 190u, 133u, 406u },
    { 190u, 422u, 731u },
    { 191u, 132u, 407u },
    { 191u, 422u, 732u },
    { 192u, 131u, 408u },
    { 192u, 422u, 733u },
    { 193u, 130u, 409u },
    { 193u, 422u, 734u },
    { 194u, 128u, 410u },
    { 194u, 422u, 736u },
    { 195u, 127u, 411u },
    { 195u, 422u, 737u },
    { 196u, 126u, 412u },
    { 196u, 422u, 738u },
    { 197u, 125u, 413u },
    { 197u, 422u, 739u },
    { 198u, 125u, 414u },
    { 198u, 422u, 739u },
    { 199u, 124u, 415u },
    { 199u, 422u, 740u },
    { 200u, 123u, 416u },
    { 200u, 422u, 741u },
    { 201u, 122u, 417u },
    { 201u, 422u, 742u },
    { 202u, 121u, 418u },
    { 202u, 422u, 743u },
    { 203u, 120u, 418u },
    { 203u, 423u, 744u },
    { 204u, 119u, 419u },
    { 204u, 423u, 745u },
    { 205u, 118u, 420u },
    { 205u, 423u, 746u },
    { 206u, 117u, 421u },
    { 206u, 423u, 747u },
    { 207u, 117u, 421u },
    { 207u, 423u, 747u },
    { 208u, 116u, 748u },
    { 209u, 115u, 749u },
    { 210u, 114u, 750u },
    { 211u, 113u, 751u },
    { 212u, 113u, 751u },
    { 213u, 112u, 752u },
    { 214u, 111u, 753u },
    { 215u, 110u, 754u },
    { 216u, 109u, 755u },
    { 217u, 108u, 756u },
    { 218u, 107u, 757u },
    { 219u, 106u, 758u },
    { 220u, 105u, 759u },
    { 221u, 105u, 759u },
    { 222u, 104u, 760u },
    { 223u, 103u, 761u },
    { 224u, 103u, 761u },
    { 225u, 102u, 762u },
    { 226u, 102u, 762u },
    { 227u, 101u, 763u },
    { 228u, 101u, 763u },
    { 229u, 100u, 764u },
    { 230u, 99u, 765u },
    { 231u, 99u, 765u },
    { 232u, 98u, 766u },
    { 233u, 98u, 766u },
    { 234u, 97u, 767u },
    { 235u, 96u, 768u },
    { 236u, 95u, 769u },
    { 237u, 95u, 769u },
    { 238u, 94u, 770u },
    { 239u, 93u, 771u },
    { 240u, 93u, 771u },
    { 241u, 92u, 772u },
    { 242u, 92u, 772u },
    { 243u, 91u, 773u },
    { 244u, 91u, 773u },
    { 245u, 90u, 774u },
    { 246u, 90u, 774u },
    { 247u, 89u, 775u },
    { 248u, 89u, 775u },
    { 249u, 88u, 776u },
    { 250u, 88u, 776u },
    { 251u, 87u, 777u },
    { 252u, 87u, 777u },
    { 253u, 86u, 778u },
    { 254u, 86u, 778u },
    { 255u, 85u, 779u },
    { 256u, 85u, 779u },
    { 257u, 85u, 779u },
    { 258u, 84u, 780u },
    { 259u, 84u, 780u },
    { 260u, 83u, 781u },
    { 261u, 83u, 781u },
    { 262u, 82u, 782u },
    { 263u, 82u, 782u },
    { 264u, 81u, 783u },
    { 265u, 81u, 783u },
    { 266u, 80u, 784u },
    { 267u, 80u, 784u },
    { 268u, 79u, 785u },
    { 269u, 79u, 785u },
    { 270u, 78u, 786u },
    { 271u, 78u, 786u },
    { 272u, 78u, 786u },
    { 273u, 78u, 786u },
    { 274u, 77u, 787u },
    { 275u, 77u, 787u },
    { 276u, 77u, 787u },
    { 277u, 76u, 788u },
    { 278u, 76u, 788u },
    { 279u, 76u, 788u },
    { 280u, 75u, 789u },
    { 281u, 75u, 789u },
    { 282u, 75u, 789u },
    { 283u, 74u, 790u },
    { 284u, 74u, 790u },
    { 285u, 74u, 790u },
    { 286u, 73u, 791u },
    { 287u, 73u, 791u },
    { 288u, 73u, 791u },
    { 289u, 72u, 792u },
    { 290u, 72u, 792u },
    { 291u, 72u, 792u },
    { 292u, 72u, 792u },
    { 293u, 71u, 793u },
    { 294u, 71u, 793u },
    { 295u, 71u, 793u },
    { 296u, 70u, 794u },
    { 297u, 70u, 794u },
    { 298u, 70u, 794u },
    { 299u, 69u, 795u },
    { 300u, 69u, 795u },
    { 301u, 69u, 795u },
    { 302u, 68u, 796u },
    { 303u, 68u, 796u },
    { 304u, 68u, 796u },
    { 305u, 68u, 796u },
    { 306u, 67u, 797u },
    { 307u, 67u, 797u },
    { 308u, 67u, 797u },
    { 309u, 67u, 797u },
    { 310u, 67u, 797u },
    { 311u, 66u, 798u },
    { 312u, 66u, 798u },
    { 313u, 66u, 798u },
    { 314u, 66u, 798u },
    { 315u, 66u, 798u },
    { 316u, 66u, 798u },
    { 317u, 66u, 798u },
    { 318u, 65u, 799u },
    { 319u, 65u, 799u },
    { 320u, 65u, 799u },
    { 321u, 65u, 799u },
    { 322u, 65u, 799u },
    { 323u, 64u, 800u },
    { 324u, 64u, 800u },
    { 325u, 64u, 800u },
    { 326u, 64u, 800u },
    { 327u, 63u, 801u },
    { 328u, 63u, 801u },
    { 329u, 63u, 801u },
    { 330u, 63u, 801u },
    { 331u, 63u, 801u },
    { 332u, 62u, 802u },
    { 333u, 62u, 802u },
    { 334u, 62u, 802u },
    { 335u, 62u, 802u },
    { 336u, 62u, 802u },
    { 337u, 62u, 802u },
    { 338u, 62u, 802u },
    { 339u, 62u, 802u },
    { 340u, 61u, 803u },
    { 341u, 61u, 803u },
    { 342u, 61u, 803u },
    { 343u, 61u, 803u },
    { 344u, 61u, 803u },
    { 345u, 61u, 803u },
    { 346u, 61u, 803u },
    { 347u, 61u, 803u },
    { 348u, 61u, 803u },
    { 349u, 61u, 803u },
    { 350u, 61u, 803u },
    { 351u, 61u, 803u },
    { 352u, 61u, 803u },
    { 353u, 61u, 803u },
    { 354u, 61u, 803u },
    { 355u, 60u, 804u },
    { 356u, 60u, 804u },
    { 357u, 60u, 804u },
    { 358u, 60u, 804u },
    { 359u, 60u, 804u },
    { 360u, 60u, 804u },
    { 361u, 60u, 804u },
    { 362u, 60u, 804u },
    { 363u, 60u, 804u },
    { 364u, 60u, 804u },
    { 365u, 60u, 804u },
    { 366u, 60u, 804u },
    { 367u, 60u, 804u },
    { 368u, 60u, 804u },
    { 369u, 60u, 804u },
    { 370u, 59u, 805u },
    { 371u, 59u, 805u },
    { 372u, 59u, 805u },
    { 373u, 59u, 805u },
    { 374u, 59u, 805u },
    { 375u, 59u, 805u },
    { 376u, 59u, 805u },
    { 377u, 59u, 805u },
    { 378u, 59u, 805u },
    { 379u, 59u, 805u },
    { 380u, 59u, 805u },
    { 381u, 59u, 805u },
    { 382u, 59u, 805u },
    { 383u, 59u, 805u },
    { 384u, 59u, 805u },
    { 385u, 59u, 805u },
    { 386u, 59u, 805u },
    { 387u, 59u, 805u },
    { 388u, 59u, 805u },
    { 389u, 59u, 805u },
    { 390u, 59u, 805u },
    { 391u, 59u, 805u },
    { 392u, 59u, 805u },
    { 393u, 59u, 805u },
    { 394u, 59u, 805u },
    { 395u, 59u, 805u },
    { 396u, 59u, 805u },
    { 397u, 59u, 805u },
    { 398u, 59u, 805u },
    { 399u, 59u, 805u },
    { 400u, 59u, 805u },
    { 401u, 60u, 804u },
    { 402u, 60u, 804u },
    { 403u, 60u, 804u },
    { 404u, 60u, 804u },
    { 405u, 60u, 804u },
    { 406u, 60u, 804u },
    { 407u, 60u, 804u },
    { 408u, 60u, 804u },
    { 409u, 60u, 804u },
    { 410u, 60u, 804u },
    { 411u, 60u, 804u },
    { 412u, 60u, 804u },
    { 413u, 60u, 804u },
    { 414u, 60u, 804u },
    { 415u, 60u, 804u },
    { 416u, 60u, 804u },
    { 417u, 60u, 804u },
    { 418u, 61u, 803u },
    { 419u, 61u, 803u },
    { 420u, 61u, 803u },
    { 421u, 61u, 803u },
    { 422u, 61u, 803u },
    { 423u, 61u, 803u },
    { 424u, 61u, 803u },
    { 425u, 61u, 803u },
    { 426u, 61u, 803u },
    { 427u, 61u, 803u },
    { 428u, 61u, 803u },
    { 429u, 62u, 802u },
    { 430u, 62u, 802u },
    { 431u, 62u, 802u },
    { 432u, 62u, 802u },
    { 433u, 62u, 802u },
    { 434u, 62u, 802u },
    { 435u, 62u, 802u },
    { 436u, 62u, 802u },
    { 437u, 62u, 802u },
    { 438u, 62u, 802u },
    { 439u, 63u, 801u },
    { 440u, 63u, 801u },
    { 441u, 63u, 801u },
    { 442u, 63u, 801u },
    { 443u, 63u, 801u },
    { 444u, 63u, 801u },
    { 445u, 63u, 801u },
    { 446u, 63u, 801u },
    { 447u, 64u, 800u },
    { 448u, 64u, 800u },
    { 449u, 64u, 800u },
    { 450u, 64u, 800u },
    { 451u, 64u, 800u },
    { 452u, 64u, 800u },
    { 453u, 65u, 799u },
    { 454u, 65u, 799u },
    { 455u, 65u, 799u },
    { 456u, 65u, 799u },
    { 457u, 65u, 799u },
    { 458u, 65u, 799u },
    { 459u, 65u, 799u },
    { 460u, 66u, 798u },
    { 461u, 66u, 798u },
    { 462u, 66u, 798u },
    { 463u, 66u, 798u },
    { 464u, 66u, 798u },
    { 465u, 66u, 798u },
    { 466u, 66u, 798u },
    { 467u, 66u, 798u },
    { 468u, 67u, 797u },
    { 469u, 67u, 797u },
    { 470u, 67u, 797u },
    { 471u, 67u, 797u },
    { 472u, 67u, 797u },
    { 473u, 67u, 797u },
    { 474u, 68u, 796u },
    { 475u, 68u, 796u },
    { 476u, 68u, 796u },
    { 477u, 68u, 796u },
    { 478u, 68u, 796u },
    { 479u, 69u, 795u },
    { 480u, 69u, 795u },
    { 481u, 69u, 795u },
    { 482u, 69u, 795u },
    { 483u, 69u, 795u },
    { 484u, 69u, 795u },
    { 485u, 70u, 794u },
    { 486u, 70u, 794u },
    { 487u, 70u, 794u },
    { 488u, 70u, 794u },
    { 489u, 71u, 793u },
    { 490u, 71u, 793u },
    { 491u, 71u, 793u },
    { 492u, 72u, 792u },
    { 493u, 72u, 792u },
    { 494u, 72u, 792u },
    { 495u, 72u, 792u },
    { 496u, 73u, 791u },
    { 497u, 73u, 791u },
    { 498u, 73u, 791u },
    { 499u, 74u, 790u },
    { 500u, 74u, 790u },
    { 501u, 74u, 790u },
    { 502u, 74u, 790u },
    { 503u, 75u, 789u },
    { 504u, 75u, 789u },
    { 505u, 75u, 789u },
    { 506u, 75u, 789u },
    { 507u, 76u, 788u },
    { 508u, 76u, 788u },
    { 509u, 76u, 788u },
    { 510u, 76u, 788u },
    { 511u, 77u, 787u },
    { 512u, 77u, 787u },
    { 513u, 77u, 787u },
    { 514u, 77u, 787u },
    { 515u, 77u, 787u },
    { 516u, 77u, 787u },
    { 517u, 78u, 786u },
    { 518u, 78u, 786u },
    { 519u, 78u, 786u },
    { 520u, 78u, 786u },
    { 521u, 79u, 785u },
    { 522u, 79u, 785u },
    { 523u, 79u, 785u },
    { 524u, 80u, 784u },
    { 525u, 80u, 784u },
    { 526u, 81u, 783u },
    { 527u, 81u, 783u },
    { 528u, 81u, 783u },
    { 529u, 82u, 782u },
    { 530u, 82u, 782u },
    { 531u, 82u, 782u },
    { 532u, 83u, 781u },
    { 533u, 83u, 781u },
    { 534u, 83u, 781u },
    { 535u, 83u, 781u },
    { 536u, 84u, 780u },
    { 537u, 84u, 780u },
    { 538u, 84u, 780u },
    { 539u, 84u, 780u },
    { 540u, 85u, 779u },
    { 541u, 85u, 779u },
    { 542u, 85u, 779u },
    { 543u, 86u, 778u },
    { 544u, 86u, 778u },
    { 545u, 86u, 778u },
    { 546u, 87u, 777u },
    { 547u, 87u, 777u },
    { 548u, 87u, 777u },
    { 549u, 87u, 777u },
    { 550u, 88u, 776u },
    { 551u, 88u, 776u },
    { 552u, 88u, 776u },
    { 553u, 89u, 775u },
    { 554u, 89u, 775u },
    { 555u, 89u, 775u },
    { 556u, 90u, 774u },
    { 557u, 90u, 774u },
    { 558u, 91u, 773u },
    { 559u, 91u, 773u },
    { 560u, 91u, 773u },
    { 561u, 92u, 772u },
    { 562u, 92u, 772u },
    { 563u, 92u, 772u },
    { 564u, 93u, 771u },
    { 565u, 93u, 771u },
    { 566u, 93u, 771u },
    { 567u, 94u, 770u },
    { 568u, 94u, 770u },
    { 569u, 95u, 769u },
    { 570u, 95u, 769u },
    { 571u, 95u, 769u },
    { 572u, 96u, 768u },
    { 573u, 96u, 768u },
    { 574u, 96u, 768u },
    { 575u, 97u, 767u },
    { 576u, 97u, 767u },
    { 577u, 98u, 766u },
    { 578u, 98u, 766u },
    { 579u, 98u, 766u },
    { 580u, 99u, 765u },
    { 581u, 99u, 765u },
    { 582u, 100u, 764u },
    { 583u, 100u, 764u },
    { 584u, 100u, 764u },
    { 585u, 101u, 763u },
    { 586u, 101u, 763u },
    { 587u, 101u, 763u },
    { 588u, 102u, 762u },
    { 589u, 102u, 762u },
    { 590u, 103u, 761u },
    { 591u, 103u, 761u },
    { 592u, 103u, 761u },
    { 593u, 104u, 760u },
    { 594u, 104u, 760u },
    { 595u, 104u, 760u },
    { 596u, 105u, 759u },
    { 597u, 105u, 759u },
    { 598u, 106u, 758u },
    { 599u, 106u, 758u },
    { 600u, 107u, 757u },
    { 601u, 107u, 757u },
    { 602u, 108u, 756u },
    { 603u, 108u, 756u },
    { 604u, 109u, 755u },
    { 605u, 109u, 755u },
    { 606u, 110u, 754u },
    { 607u, 110u, 754u },
    { 608u, 111u, 753u },
    { 609u, 111u, 753u },
    { 610u, 112u, 752u },
    { 611u, 112u, 752u },
    { 612u, 113u, 751u },
    { 613u, 113u, 751u },
    { 614u, 114u, 750u },
    { 615u, 114u, 750u },
    { 616u, 114u, 750u },
    { 617u, 115u, 749u },
    { 618u, 115u, 749u },
    { 619u, 115u, 749u },
    { 620u, 116u, 748u },
    { 621u, 116u, 748u },
    { 622u, 117u, 747u },
    { 623u, 117u, 747u },
    { 624u, 117u, 747u },
    { 625u, 118u, 746u },
    { 626u, 118u, 746u },
    { 627u, 119u, 745u },
    { 628u, 119u, 745u },
    { 629u, 120u, 744u },
    { 630u, 120u, 744u },
    { 631u, 121u, 743u },
    { 632u, 121u, 743u },
    { 633u, 122u, 742u },
    { 634u, 122u, 742u },
    { 635u, 123u, 741u },
    { 636u, 123u, 741u },
    { 637u, 124u, 740u },
    { 638u, 124u, 740u },
    { 639u, 125u, 739u },
    { 640u, 125u, 739u },
    { 641u, 126u, 738u },
    { 642u, 127u, 737u },
    { 643u, 127u, 737u },
    { 644u, 128u, 736u },
    { 645u, 128u, 736u },
    { 646u, 129u, 735u },
    { 647u, 130u, 734u },
    { 648u, 130u, 734u },
    { 649u, 131u, 733u },
    { 650u, 131u, 733u },
    { 651u, 132u, 732u },
    { 652u, 132u, 732u },
    { 653u, 133u, 731u },
    { 654u, 133u, 731u },
    { 655u, 134u, 730u },
    { 656u, 134u, 730u },
    { 657u, 135u, 729u },
    { 658u, 135u, 729u },
    { 659u, 136u, 728u },
    { 660u, 136u, 728u },
    { 661u, 137u, 727u },
    { 662u, 137u, 727u },
    { 663u, 138u, 726u },
    { 664u, 138u, 726u },
    { 665u, 139u, 725u },
    { 666u, 139u, 725u },
    { 667u, 140u, 724u },
    { 668u, 140u, 724u },
    { 669u, 141u, 723u },
    { 670u, 141u, 723u },
    { 671u, 142u, 722u },
    { 672u, 143u, 721u },
    { 673u, 143u, 721u },
    { 674u, 144u, 720u },
    { 675u, 144u, 720u },
    { 676u, 145u, 719u },
    { 677u, 146u, 718u },
    { 678u, 146u, 718u },
    { 679u, 147u, 717u },
    { 680u, 147u, 717u },
    { 681u, 148u, 716u },
    { 682u, 149u, 715u },
    { 683u, 149u, 715u },
    { 684u, 150u, 714u },
    { 685u, 150u, 714u },
    { 686u, 151u, 713u },
    { 687u, 152u, 712u },
    { 688u, 152u, 712u },
    { 689u, 153u, 711u },
    { 690u, 154u, 710u },
    { 691u, 154u, 710u },
    { 692u, 155u, 709u },
    { 693u, 156u, 708u },
    { 694u, 156u, 708u },
    { 695u, 157u, 707u },
    { 696u, 158u, 706u },
    { 697u, 158u, 706u },
    { 698u, 159u, 705u },
    { 699u, 159u, 705u },
    { 700u, 160u, 704u },
    { 701u, 161u, 703u },
    { 702u, 161u, 703u },
    { 703u, 162u, 702u },
    { 704u, 162u, 702u },
    { 705u, 163u, 701u },
    { 706u, 164u, 700u },
    { 707u, 164u, 700u },
    { 708u, 165u, 699u },
    { 709u, 166u, 698u },
    { 710u, 166u, 698u },
    { 711u, 167u, 697u },
    { 712u, 168u, 696u },
    { 713u, 168u, 696u },
    { 714u, 169u, 695u },
    { 715u, 170u, 694u },
    { 716u, 170u, 694u },
    { 717u, 171u, 693u },
    { 718u, 172u, 692u },
    { 719u, 172u, 692u },
    { 720u, 173u, 691u },
    { 721u, 174u, 690u },
    { 722u, 174u, 690u },
    { 723u, 175u, 689u },
    { 724u, 176u, 688u },
    { 725u, 177u, 687u },
    { 726u, 177u, 687u },
    { 727u, 178u, 686u },
    { 728u, 179u, 685u },
    { 729u, 180u, 684u },
    { 730u, 180u, 684u },
    { 731u, 181u, 683u },
    { 732u, 182u, 682u },
    { 733u, 183u, 681u },
    { 734u, 184u, 680u },
    { 735u, 184u, 680u },
    { 736u, 185u, 679u },
    { 737u, 186u, 678u },
    { 738u, 187u, 677u },
    { 739u, 187u, 677u },
    { 740u, 188u, 676u },
    { 741u, 189u, 675u },
    { 742u, 190u, 674u },
    { 743u, 191u, 673u },
    { 744u, 191u, 673u },
    { 745u, 192u, 672u },
    { 746u, 193u, 671u },
    { 747u, 194u, 670u },
    { 748u, 194u, 670u },
    { 749u, 195u, 669u },
    { 750u, 196u, 668u },
    { 751u, 197u, 667u },
    { 752u, 198u, 666u },
    { 753u, 199u, 665u },
    { 754u, 199u, 665u },
    { 755u, 200u, 664u },
    { 756u, 201u, 663u },
    { 757u, 202u, 662u },
    { 758u, 203u, 661u },
    { 759u, 204u, 660u },
    { 760u, 205u, 659u },
    { 761u, 206u, 658u },
    { 762u, 206u, 658u },
    { 763u, 207u, 657u },
    { 764u, 208u, 656u },
    { 765u, 209u, 655u },
    { 766u, 210u, 654u },
    { 767u, 211u, 653u },
    { 768u, 212u, 652u },
    { 769u, 213u, 651u },
    { 770u, 213u, 651u },
    { 771u, 214u, 650u },
    { 772u, 215u, 649u },
    { 773u, 216u, 648u },
    { 774u, 217u, 647u },
    { 775u, 218u, 646u },
    { 776u, 219u, 645u },
    { 777u, 220u, 644u },
    { 778u, 220u, 644u },
    { 779u, 221u, 643u },
    { 780u, 222u, 642u },
    { 781u, 223u, 641u },
    { 782u, 224u, 640u },
    { 783u, 225u, 639u },
    { 784u, 226u, 638u },
    { 785u, 228u, 636u },
    { 786u, 229u, 635u },
    { 787u, 230u, 634u },
    { 788u, 231u, 633u },
    { 789u, 232u, 632u },
    { 790u, 233u, 631u },
    { 791u, 234u, 630u },
    { 792u, 235u, 629u },
    { 793u, 236u, 628u },
    { 794u, 237u, 627u },
    { 795u, 238u, 626u },
    { 796u, 239u, 625u },
    { 797u, 240u, 624u },
    { 798u, 241u, 623u },
    { 799u, 243u, 621u },
    { 800u, 244u, 620u },
    { 801u, 245u, 619u },
    { 802u, 246u, 618u },
    { 803u, 247u, 617u },
    { 804u, 248u, 616u },
    { 805u, 250u, 614u },
    { 806u, 251u, 613u },
    { 807u, 252u, 612u },
    { 808u, 253u, 611u },
    { 809u, 254u, 610u },
    { 810u, 255u, 609u },
    { 811u, 256u, 608u },
    { 812u, 258u, 606u },
    { 813u, 259u, 605u },
    { 814u, 260u, 604u },
    { 815u, 261u, 603u },
    { 816u, 262u, 602u },
    { 817u, 264u, 600u },
    { 818u, 265u, 599u },
    { 819u, 267u, 597u },
    { 820u, 268u, 596u },
    { 821u, 269u, 595u },
    { 822u, 271u, 593u },
    { 823u, 272u, 592u },
    { 824u, 273u, 591u },
    { 825u, 275u, 589u },
    { 826u, 276u, 588u },
    { 827u, 278u, 586u },
    { 828u, 279u, 585u },
    { 829u, 281u, 583u },
    { 830u, 282u, 582u },
    { 831u, 284u, 580u },
    { 832u, 286u, 578u },
    { 833u, 287u, 577u },
    { 834u, 289u, 575u },
    { 835u, 290u, 430u },
    { 835u, 434u, 574u },
    { 836u, 292u, 428u },
    { 836u, 436u, 572u },
    { 837u, 294u, 427u },
    { 837u, 437u, 570u },
    { 838u, 295u, 425u },
    { 838u, 439u, 569u },
    { 839u, 297u, 423u },
    { 839u, 441u, 567u },
    { 840u, 298u, 421u },
    { 840u, 443u, 566u },
    { 841u, 300u, 419u },
    { 841u, 445u, 564u },
    { 842u, 302u, 417u },
    { 842u, 447u, 562u },
    { 843u, 304u, 415u },
    { 843u, 449u, 560u },
    { 844u, 306u, 413u },
    { 844u, 451u, 558u },
    { 845u, 308u, 410u },
    { 845u, 454u, 556u },
    { 846u, 310u, 408u },
    { 846u, 456u, 554u },
    { 847u, 311u, 406u },
    { 847u, 458u, 553u },
    { 848u, 315u, 404u },
    { 848u, 460u, 549u },
    { 849u, 318u, 402u },
    { 849u, 462u, 546u },
    { 850u, 320u, 399u },
    { 850u, 465u, 544u },
    { 851u, 321u, 397u },
    { 851u, 467u, 543u },
    { 852u, 324u, 392u },
    { 852u, 472u, 540u },
    { 853u, 327u, 390u },
    { 853u, 474u, 537u },
    { 854u, 331u, 387u },
    { 854u, 477u, 533u },
    { 855u, 337u, 382u },
    { 855u, 482u, 527u },
    { 856u, 340u, 377u },
    { 856u, 487u, 524u },
    { 857u, 349u, 369u },
    { 857u, 495u, 515u },

};

static bool a630_a099d_attempted;

static bool
 a630_a099d_ring_preflight(void)
{
    uint32_t pending = (a630_a097_ring_write + A630_A097_GPU_RING_WORDS -
        a630_a097_ring_sent) % A630_A097_GPU_RING_WORDS;

    if (pending != 0u) {
        printf("a630: Alpha 0.9.9D: CP ring is not idle at batch start, pending=%u words\n", pending);
        return false;
    }
    if (A630_A099D_BATCH_WORD_BUDGET >= (A630_A097_GPU_RING_WORDS / 2u)) {
        printf("a630: Alpha 0.9.9D: per-batch PM4 budget exceeds the safe ring limit\n");
        return false;
    }
    printf("a630: Alpha 0.9.9D: PM4 preflight passed, draws=%u batches=%u max_batch_words=%u ring=%u words\n",
        A630_A099D_DRAW_CALLS,
        (A630_A099D_DRAW_CALLS + A630_A099D_BLITS_PER_BATCH - 1u) /
            A630_A099D_BLITS_PER_BATCH,
        A630_A099D_BATCH_WORD_BUDGET, A630_A097_GPU_RING_WORDS);
    return true;
}

static void
 a630_a099d_queue_one_draw(uint32_t draw_index)
{
    if (draw_index == 0u) {
        /* Clear every visible target pixel, including all margins, to opaque black. */
        a630_a099c_ring_fill_rect(0u, 0u,
            A630_A099B_TARGET_WIDTH - 1u, A630_A099B_TARGET_HEIGHT - 1u,
            0u, 0u, 0u);
    } else {
        const struct a630_a099d_span *span = &a630_a099d_spans[draw_index - 1u];
        uint32_t x0 = A630_A099D_ICON_ORIGIN_X + (uint32_t)span->left;
        uint32_t x1 = A630_A099D_ICON_ORIGIN_X + (uint32_t)span->right;
        uint32_t y = A630_A099D_ICON_ORIGIN_Y + (uint32_t)span->y;

        /* Solid red: the established blitter writes BGRA = 00 00 FF FF. */
        a630_a099c_ring_fill_rect(x0, y, x1, y, 255u, 0u, 0u);
    }
}

static bool
 a630_a099d_queue_apple(void)
{
    for (uint32_t batch_start = 0u; batch_start < A630_A099D_DRAW_CALLS;
         batch_start += A630_A099D_BLITS_PER_BATCH) {
        uint32_t batch_count = A630_A099D_DRAW_CALLS - batch_start;
        if (batch_count > A630_A099D_BLITS_PER_BATCH) {
            batch_count = A630_A099D_BLITS_PER_BATCH;
        }

        if (batch_start == 0u) {
            a630_a097_ring_command(A630_A099B_CP_SET_MARKER, 1u);
            a630_a097_ring_word(14u);
            a630_a099b_ring_register(A630_A099B_RB_CCU_CNTL, 0x10000000u);
        }

        for (uint32_t i = 0u; i < batch_count; i++) {
            a630_a099d_queue_one_draw(batch_start + i);
        }

        if ((batch_start + batch_count) == A630_A099D_DRAW_CALLS) {
            a630_a097_ring_command(A630_A099B_CP_EVENT_WRITE, 4u);
            a630_a097_ring_word(A630_A099B_EVENT_FLUSH_COLOR);
            a630_a097_ring_word((uint32_t)(A630_A097_GPU_SCRATCH_IOVA + 32u));
            a630_a097_ring_word(0u);
            a630_a097_ring_word(A630_A099B_COLOR_FLUSH_TAG);

            a630_a097_ring_command(A630_A099B_CP_EVENT_WRITE, 4u);
            a630_a097_ring_word(A630_A099B_EVENT_CACHE_FLUSH);
            a630_a097_ring_word((uint32_t)(A630_A097_GPU_SCRATCH_IOVA + 16u));
            a630_a097_ring_word(0u);
            a630_a097_ring_word(A630_A099B_CACHE_FLUSH_TAG);
            a630_a097_ring_command(A630_A099B_CP_WAIT_FOR_IDLE, 0u);
        }

        if (!a630_a097_ring_run("Stage 18D red apple blit batch")) {
            printf("a630: Alpha 0.9.9D: CP batch failed at draw=%u count=%u; frame not presented\n",
                batch_start, batch_count);
            return false;
        }
        printf("a630: Alpha 0.9.9D: completed blit batch %u..%u\n",
            batch_start, batch_start + batch_count - 1u);
    }
    return true;
}

static bool
 a630_a099d_verify_and_present(void)
{
    const volatile uint8_t *pixels;
    volatile uint32_t *scratch = (volatile uint32_t *)(uintptr_t)a630_a072_scratch_va;
    uint32_t checked = 0u;
    uint32_t mismatches = 0u;
    uint32_t hold_frames = A630_A099D_DEFAULT_HOLD_FRAMES;
    uint32_t hold_us;

    a630_a094_cache_invalidate(a630_a072_scratch_va, A630_A072_PAGE_SIZE);
    if (scratch[8] != A630_A099B_COLOR_FLUSH_TAG ||
        scratch[4] != A630_A099B_CACHE_FLUSH_TAG) {
        printf("a630: Alpha 0.9.9D: GPU completion/cache event tags mismatch, color=%#x cache=%#x\n",
            scratch[8], scratch[4]);
        return false;
    }

    a630_a094_cache_invalidate(a630_a099b_target.va, a630_a099b_target.alloc_bytes);
    pixels = (const volatile uint8_t *)(uintptr_t)a630_a099b_target.va;

    for (uint32_t i = 0u; i < A630_A099D_SPAN_COUNT; i++) {
        const struct a630_a099d_span *span = &a630_a099d_spans[i];
        uint32_t y = A630_A099D_ICON_ORIGIN_Y + (uint32_t)span->y;
        uint32_t sample_x[3] = {
            A630_A099D_ICON_ORIGIN_X + (uint32_t)span->left,
            A630_A099D_ICON_ORIGIN_X + ((uint32_t)span->left + (uint32_t)span->right) / 2u,
            A630_A099D_ICON_ORIGIN_X + (uint32_t)span->right
        };

        for (uint32_t sample = 0u; sample < 3u; sample++) {
            uint64_t offset = (uint64_t)y * (uint64_t)A630_A099B_TARGET_ROW_BYTES +
                (uint64_t)sample_x[sample] * 4u;
            checked++;
            if (pixels[offset + 0u] != A630_A099D_EXPECTED_RED_B ||
                pixels[offset + 1u] != A630_A099D_EXPECTED_RED_G ||
                pixels[offset + 2u] != A630_A099D_EXPECTED_RED_R ||
                pixels[offset + 3u] != A630_A099D_EXPECTED_ALPHA) {
                if (mismatches < 8u) {
                    printf("a630: Alpha 0.9.9D: red span readback mismatch span=%u sample=%u x=%u y=%u\n",
                        i, sample, sample_x[sample], y);
                    printf("a630: Alpha 0.9.9D: red span got BGRA=%u,%u,%u,%u\n",
                        pixels[offset + 0u], pixels[offset + 1u],
                        pixels[offset + 2u], pixels[offset + 3u]);
                }
                mismatches++;
            }
        }
    }

    /* Four corners and four edge midpoints must remain opaque black. */
    {
        const uint32_t clear_x[A630_A099D_CLEAR_SAMPLES] = {
            0u, A630_A099B_TARGET_WIDTH - 1u, 0u, A630_A099B_TARGET_WIDTH - 1u,
            A630_A099B_TARGET_WIDTH / 2u, A630_A099B_TARGET_WIDTH / 2u,
            0u, A630_A099B_TARGET_WIDTH - 1u
        };
        const uint32_t clear_y[A630_A099D_CLEAR_SAMPLES] = {
            0u, 0u, A630_A099B_TARGET_HEIGHT - 1u, A630_A099B_TARGET_HEIGHT - 1u,
            0u, A630_A099B_TARGET_HEIGHT - 1u,
            A630_A099B_TARGET_HEIGHT / 2u, A630_A099B_TARGET_HEIGHT / 2u
        };
        for (uint32_t i = 0u; i < A630_A099D_CLEAR_SAMPLES; i++) {
            uint64_t offset = (uint64_t)clear_y[i] * (uint64_t)A630_A099B_TARGET_ROW_BYTES +
                (uint64_t)clear_x[i] * 4u;
            checked++;
            if (pixels[offset + 0u] != 0u || pixels[offset + 1u] != 0u ||
                pixels[offset + 2u] != 0u || pixels[offset + 3u] != 255u) {
                if (mismatches < 8u) {
                    printf("a630: Alpha 0.9.9D: opaque-black clear sample mismatch sample=%u x=%u y=%u got BGRA=%u,%u,%u,%u\n",
                        i, clear_x[i], clear_y[i], pixels[offset + 0u], pixels[offset + 1u],
                        pixels[offset + 2u], pixels[offset + 3u]);
                }
                mismatches++;
            }
        }
    }

    if (mismatches != 0u || checked != A630_A099D_EXPECTED_CHECKS) {
        printf("a630: Alpha 0.9.9D: readback failed, checked=%u expected=%u mismatches=%u; frame not presented\n",
            checked, A630_A099D_EXPECTED_CHECKS, mismatches);
        return false;
    }

    (void)PE_parse_boot_argn("adreno_18d_hold_frames", &hold_frames, sizeof(hold_frames));
    if (hold_frames > A630_A099D_MAX_HOLD_FRAMES) {
        printf("a630: Alpha 0.9.9D: adreno_18d_hold_frames=%u exceeds safe limit; clamping to %u\n",
            hold_frames, A630_A099D_MAX_HOLD_FRAMES);
        hold_frames = A630_A099D_MAX_HOLD_FRAMES;
    }
    hold_us = (uint32_t)(((uint64_t)hold_frames * 1000000ull + 30u) / 60u);

    printf("a630: Alpha 0.9.9D: verified %u span fills, red BGRA=0,0,255,255, and %u opaque-black clear samples\n",
        A630_A099D_SPAN_COUNT, A630_A099D_CLEAR_SAMPLES);
    printf("a630: Alpha 0.9.9D: presenting native-resolution 1080x2280 red apple frame; holding %u refresh periods (~%u ms)\n",
        hold_frames, (hold_us + 500u) / 1000u);
    MiniIOMobileFramebufferShow((const uint8_t *)(uintptr_t)a630_a099b_target.va,
        A630_A099B_TARGET_WIDTH, A630_A099B_TARGET_HEIGHT, A630_A099B_TARGET_ROW_BYTES);
    if (hold_us != 0u) delay_for_interval(hold_us, NSEC_PER_USEC);
    return true;
}

static bool
 a630_a099d_stage18d(void)
{
    volatile uint32_t *scratch = (volatile uint32_t *)(uintptr_t)a630_a072_scratch_va;

    if (a630_a099d_attempted) {
        printf("a630: Alpha 0.9.9D: Stage 18D is one-shot per boot; refusing a second attempt\n");
        return false;
    }
    a630_a099d_attempted = true;

    printf("a630: Enchilada Adreno 630 Alpha 0.9.9D, Stage 18D native-resolution red apple test\n");
    printf("a630: clearing the 1080x2280 target to opaque black, then drawing 1,016 red horizontal spans\n");
    printf("a630: reusing the validated Stage 17 CP/SMMU state and Stage 18B target mapping\n");
    printf("a630: using only the proven solid-color 2D blitter, not new GPU packet types\n");

    if (!a630_a097_complete || !a630_a097_power_ready ||
        !a630_a097_smmu_ready || !a630_a097_zap_authenticated ||
        !a630_a097_cp_ready) {
        printf("a630: Alpha 0.9.9D: Stage 17 completion invariants are not all set; no blitter commands submitted\n");
        return false;
    }
    if (!a630_a099b_console_preflight()) return false;
    if (!a630_a099b_map_target()) return false;
    if (!a630_a099d_ring_preflight()) return false;

    scratch[4] = 0u;
    scratch[8] = 0u;
    a630_a072_clean_to_memory(a630_a072_scratch_va, A630_A072_PAGE_SIZE);
    a630_a093_barrier();

    if (!a630_a099d_queue_apple()) {
        printf("a630: Alpha 0.9.9D: apple render batch sequence failed; frame not presented\n");
        return false;
    }
    if (!a630_a099d_verify_and_present()) {
        printf("a630: Alpha 0.9.9D: GPU apple readback/presentation verification failed\n");
        return false;
    }

    printf("a630: Alpha 0.9.9D: red apple silhouette and black clear verified; Stage 18D complete\n");
    return true;
}

#endif /* HAKIOS_A630_ALPHA099D_INC */

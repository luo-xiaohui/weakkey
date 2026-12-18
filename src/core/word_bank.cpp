#include "core/word_bank.hpp"

#include <charconv>
#include <cmath>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace weakkey::core {
namespace {

constexpr auto kWords = R"(
the be to of and a in that have it for not on with
he as you do at this but his by from they we say her
she or an will my one all would there their what so up out
if about who get which go me when make can like time no just
him know take people into year your good some could them see other than
then now look only come its over think also back after use two how
our work first well way even new want because any these give day most
us is was are been has had were said did made find here thing
many where much through long down should before very must between each own same
while last might great old off still never under world school house again small
every place right high another life home end few hand around part play turn
real leave call keep point start hold kind need feel seem ask show try
tell move live believe bring happen write provide sit stand lose pay meet include
continue set learn change lead understand watch follow stop create speak read allow add
spend grow open walk win offer remember love consider appear buy wait serve die
send expect build stay fall cut reach kill remain suggest raise pass sell require
report decide pull break carry drive explain hope develop thank receive join agree support
produce eat cover catch draw choose cause wish fill dream laugh smile water room
mother area money story fact month lot study book eye job word business issue
side head problem service friend father power hour game line member law car city
name team minute idea kid body information face others level office door health person
art war history party result morning reason research girl guy moment air teacher force
education foot boy age policy process music market sense nation plan college interest death
experience effect class control care field development role effort rate heart drug leader light
voice wife police mind price decision son view relationship town road arm difference value
building action model season society tax director position player record paper space ground form
event official matter center couple site project activity star table court oil situation cost
industry figure street image phone data picture practice piece land product doctor wall patient
worker news test movie north technology step baby computer type attention film tree source
organization hair window evidence population truth bank human rock chance rule fire summer letter
choice garden energy past fish king island river page system question country program government
number group company week family student important little large different big young next early
public bad able better best free sure clear late hard major whole strong possible
special black white red blue green yellow brown dark simple quick quiet quite rather
ready easy happy recent certain personal short low single local social national general natural
political economic military medical federal final central common poor fine huge cold hot warm
deep wide full true wrong private serious similar main current likely available always often
sometimes usually really almost already actually probably perhaps maybe together however although though whether
since until upon within without across behind beyond along among above below toward against
during except inside outside quickly slowly simply exactly clearly finally nearly suddenly certainly especially
directly fully easily recently strongly accept act address admit adult affect afraid agency agent
ago ahead alone amount analysis animal answer anyone anything apply approach argue arrive article
artist assume attack audience author avoid ball bar base beat beautiful bed behavior benefit
bill bird blood board boat born box brother budget camera campaign cancer capital card
career case cell century chair challenge character charge check child church citizen claim coach
collection color commercial community compare concern condition conference congress consumer contain conversation corner council
crime cultural culture cup customer daughter dead deal debate defense degree democrat describe design
despite detail determine dinner direction discover discussion disease dog drop economy edge either election
else employee enjoy enough enter entire environment establish evening example executive exist expert factor
fail fear feeling fight finger firm floor fly focus forget forward future gas generation
goal gun hang heavy herself hit hospital hotel husband identify imagine improve increase indeed
indicate individual instead institution international interview investment itself journey judge key kitchen knowledge language
later lawyer lay least leg less list listen loss machine magazine maintain manage manager
marriage material mean measure media meeting memory mention message method middle million mission modern
movement myself nature near network nice none nor note nothing notice occur officer onto
operation opportunity option order owner pain painting parent particular partner peace perform performance period
physical pick plant pressure pretty prevent prove purpose quality range realize recognize reduce reflect
region relate release remove represent republican resource respond response rest return reveal rich risk
scene science scientist score sea seat section security senior series share shoot shoulder sign
significant sister skill skin soldier somebody someone something somewhere song sort sound south southern
speech sport staff stage standard statement station stock store strategy structure style subject success
successful suffer surface task teach teaching television tend term theory third thought threat throughout
thus total tough training travel treat treatment trial trip trouble unit vote weapon weight
west western whatever wind woman wonder worry writer yard yeah yes yet yourself quiz
quote queen quarter square equal unique liquid squeeze request equip frequent sequence zero zone
size prize lazy crazy freeze puzzle dozen amazing organize horizon breeze bronze fix mix
six wax text extra exact exam explore express extend extreme index relax complex jump
joke juice jacket jungle object adjust injury reject jazz kick kiss knee knife knock
known kept basket broken blanket thick darkness weekend why wave wash wild wood worth
winter swing visit village valley violin ever seven eleven twelve twenty gray guard guess
guide gift glad glass gold golf grab grade grand grass gather bridge orange orbit
ought oven ocean oxygen online puppy pepper apple supply suppose upper copper hopper sample
unless useful usual sugar survey bundle tunnel burden hello pillow fellow swallow bottle battle
settle three throw thumb thin thousand mouth length strength night sight bright flight height
eight straight motion notion lotion potion fiction string stretch strike struggle straw stream stress
strict whose whale wheel whisper
)";

constexpr auto kBigramFrequencies = R"(
in92.7 th85.5 er78.4 re73.7 an70 he70 on68.8 es59.3 or57.8 at55 te54.8 ti52.4
en50.6 ar46.4 st46.3 nd44.2 al43.5 nt41.8 it41.1 to41.1 se38.6 ng38 is37.8 ed36.2
le35.5 me35.2 ou35 co34.5 io32.7 ri31.4 ic31.3 ne31.2 de30.7 ro29.9 li29.6 ve29.1
ra28.6 ea28.6 of27.8 as27.2 ce26.3 ma26 ha25.4 ur24.4 ca24.2 om23.9 ta23.9 ll23.8
si23.7 ch23.3 el22.9 ho22.2 hi22.2 la21.9 pr21.6 fo21.3 us20.7 il20.5 ac20.3 ec20.2
ct20.1 di19.5 ns19.3 ge19.2 et18.5 ot18.2 lo18.2 rs18 be17.9 ie17.3 pe17.2 tr17.1
rt17.1 ss16.8 ts16.8 pa16.7 no16.5 na16.3 vi16.1 po15.9 un15.7 em15.6 ee15.5 ol15.3
ad15.2 ut15.1 so15.1 ni14.4 am14.2 nc14.1 mo14 wi14 ai13.5 ow12.9 fi12.8 ia12.7
we12.7 mi12.5 sh12.5 ag12 su11.8 id11.8 pl11.8 op11.7 os11.4 ir11.4 ly11.3 da11.2
ay11.2 oo11.1 ig10.9 ry10.7 iv10.7 wa10.6 ul10.6 yo10.4 ci10.2 im10 tu9.8 bo9.7
bl9.6 ck9.6 ty9.5 sa9.5 ke9.5 ab9.4 fr9.3 ev9.3 ew9.3 mp9.2 ba9.1 ex9
do9 ap8.9 od8.9 fe8.7 rd8.5 sp8.1 cl8.1 wh8.1 av8 bu7.9 gr7.8 ov7.7
gh7.7 wo7.5 oc7.5 ld7.5 rm7.4 rc7.4 ga7.4 sc7.3 ls7.2 if7.2 rn7.1 gi7
ep6.9 uc6.9 va6.7 cr6.7 by6.6 um6.5 cu6.5 du6.4 pp6.4 up6.3 pi6.3 tt6.2
fa6.1 go6.1 ds6 ue5.8 bi5.8 qu5.8 eg5.7 og5.7 au5.7 lu5.6 ff5.6 ip5.6
ru5.3 lt5.3 ki5.3 ua5.2 br5.1 mm5 ht5 rk5 ph4.9 pu4.9 ef4.8 mb4.7
ms4.7 ui4.7 ub4.5 ey4.5 rv4.4 ei4.4 rr4.4 mu4.4 ys4.3 nu4.3 ny4.2 ud4.1
ob4.1 pt4.1 ok4.1 ak4.1 eb4.1 nn4.1 nf4 ye4 ws3.9 fu3.9 ks3.9 gu3.8
rg3.8 ug3.8 ib3.7 dr3.7 oa3.6 nl3.5 nk3.5 cc3.5 rl3.4 ft3.3 jo3.2 eo3.1
tl3.1 oi3.1 wn3 dd3 tw2.9 ps2.9 gn2.9 af2.9 hr2.8 ju2.8 gs2.7 ja2.7
cy2.7 bs2.6 my2.6 je2.6 fl2.6 sy2.6 vo2.4 hu2.4 iz2.3 sl2.3 cs2.3 xt2.3
gl2.2 sk2.2 xp2.2 eq2.1 aw2.1 dv2.1 sm2 pm2 nv2 ze2 tc1.9 ik1.8
lp1.8 dy1.7 oy1.7 rp1.6 tm1.6 hy1.6 hn1.5 oe1.5 sw1.4 kn1.4 gy1.4 eu1.4
lf1.4 rf1.3 py1.3 ka1.3 yp1.2 nm1.2 dl1.2 ax1.2 wr1.2 dg1.1 xi1.1 uy1.1
ym1.1 rb1.1 yr1.1 ox1.1 ek1.1 ah1 az1 oh1 ya1 xe1 lv1 xa0.9
ix0.9 za0.9 yi0.9 gg0.9 lm0.9 xc0.9 bj0.9 yl0.9 eh0.9 zi0.8 lk0.8 uf0.8
lc0.8 dm0.8 pd0.8 gt0.8 sb0.7 sd0.7 oj0.7 tn0.7 cd0.7 yt0.7 hs0.6 uk0.6
bb0.6 ii0.6 rw0.6 iu0.6 yn0.6 lb0.6 bm0.6 sn0.6 sf0.6 dw0.6 ko0.6 db0.6
zo0.6 vd0.6 kl0.6 hl0.6 ae0.5 uo0.5 yc0.5 pc0.5 aq0.5 sr0.5 wl0.5 iq0.5
dc0.5 ml0.5 dn0.4 mc0.4 tp0.4 nh0.4 nj0.4 fy0.4 ky0.4 lr0.4 hm0.4 bt0.4
tv0.4 tb0.4 yw0.4 gm0.4 nr0.4 td0.4 aj0.4 ux0.4 rh0.4 tf0.4 sq0.4 bc0.3
yb0.3 mn0.3 lg0.3 lw0.3 yd0.3 fs0.3 dt0.3 nb0.3 ji0.3 tg0.3 aa0.3 kb0.3
df0.3 hp0.3 np0.3 wt0.3 xx0.3 dj0.3 mt0.2 ez0.2 zz0.2 pg0.2 nw0.2 ao0.2
hd0.2 hw0.2 xu0.2 ku0.2
)";

} // namespace

const std::vector<int> WordBank::kEmptyIndices;

const WordBank& WordBank::instance() {
  static const WordBank bank;
  return bank;
}

WordBank::WordBank() {
  std::istringstream words(kWords);
  words.imbue(std::locale::classic());
  for (std::string word; words >> word;) {
    const auto index = static_cast<int>(words_.size());
    for (std::size_t i = 0; i < word.size(); ++i) {
      auto& letters = letterIndex_[word[i]];
      if (letters.empty() || letters.back() != index) letters.push_back(index);
      if (i == 0) continue;
      auto& bigrams = bigramIndex_[word.substr(i - 1, 2)];
      if (bigrams.empty() || bigrams.back() != index) bigrams.push_back(index);
    }
    words_.push_back(std::move(word));
  }

  constexpr std::string_view whitespace = " \t\r\n";
  const std::string_view frequencies(kBigramFrequencies);
  bigramFreq_.reserve(400);
  for (auto start = frequencies.find_first_not_of(whitespace); start != std::string_view::npos;) {
    const auto end = frequencies.find_first_of(whitespace, start);
    const auto entry = frequencies.substr(start, end - start);
    const char* last = entry.data() + entry.size();
    int whole = 0;
    const auto parsed = std::from_chars(entry.data() + 2, last, whole);
    if (parsed.ec != std::errc{}) throw std::logic_error("Invalid built-in bigram frequency");
    int tenths = whole * 10;
    if (parsed.ptr != last) {
      const auto fraction = entry.substr(static_cast<std::size_t>(parsed.ptr - entry.data()));
      if (fraction.size() != 2 || fraction[0] != '.' || fraction[1] < '0' || fraction[1] > '9') {
        throw std::logic_error("Invalid built-in bigram frequency");
      }
      tenths += fraction[1] - '0';
    }
    bigramFreq_.emplace(entry.substr(0, 2), tenths / 10.0);
    start = end == std::string_view::npos ? end : frequencies.find_first_not_of(whitespace, end);
  }
}

const std::vector<int>& WordBank::wordsForLetter(char c) const {
  const auto it = letterIndex_.find(c);
  return it == letterIndex_.end() ? kEmptyIndices : it->second;
}

const std::vector<int>& WordBank::wordsForBigram(const std::string& bigram) const {
  const auto it = bigramIndex_.find(bigram);
  return it == bigramIndex_.end() ? kEmptyIndices : it->second;
}

double WordBank::bigramFrequency(const std::string& bigram) const {
  const auto it = bigramFreq_.find(bigram);
  return it == bigramFreq_.end() ? 0.05 : it->second;
}

double WordBank::wordFreqWeight(int index) const {
  return 1.0 / std::sqrt(index + 15.0);
}

} // namespace weakkey::core

// AUTO-GENERATED from spec/en-word-bank.txt via scripts/generate-word-bank.mjs — DO NOT EDIT DIRECTLY
#include "core/word_bank.hpp"

#include <array>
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

constexpr std::array<std::string_view, 7> kWordChunks = {
R"(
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
political economic military medical federal final central common poor fine
)",
R"(
huge cold hot warm deep wide full true wrong private serious similar main current
likely available always often sometimes usually really almost already actually probably perhaps maybe together
however although though whether since until upon within without across behind beyond along among
above below toward against during except inside outside quickly slowly simply exactly clearly finally
nearly suddenly certainly especially directly fully easily recently strongly accept act address admit adult
affect afraid agency agent ago ahead alone amount analysis animal answer anyone anything apply
approach argue arrive article artist assume attack audience author avoid ball bar base beat
beautiful bed behavior benefit bill bird blood board boat born box brother budget camera
campaign cancer capital card career case cell century chair challenge character charge check child
church citizen claim coach collection color commercial community compare concern condition conference congress consumer
contain conversation corner council crime cultural culture cup customer daughter dead deal debate defense
degree democrat describe design despite detail determine dinner direction discover discussion disease dog drop
economy edge either election else employee enjoy enough enter entire environment establish evening example
executive exist expert factor fail fear feeling fight finger firm floor fly focus forget
forward future gas generation goal gun hang heavy herself hit hospital hotel husband identify
imagine improve increase indeed indicate individual instead institution international interview investment itself journey judge
key kitchen knowledge language later lawyer lay least leg less list listen loss machine
magazine maintain manage manager marriage material mean measure media meeting memory mention message method
middle million mission modern movement myself nature near network nice none nor note nothing
notice occur officer onto operation opportunity option order owner pain painting parent particular partner
peace perform performance period physical pick plant pressure pretty prevent prove purpose quality range
realize recognize reduce reflect region relate release remove represent republican resource respond response rest
return reveal rich risk scene science scientist score sea seat section security senior series
share shoot shoulder sign significant sister skill skin soldier somebody someone something somewhere song
sort sound south southern speech sport staff stage standard statement station stock store strategy
structure style subject success successful suffer surface task teach teaching television tend term theory
third thought threat throughout thus total tough training travel treat treatment trial trip trouble
unit vote weapon weight west western whatever wind woman wonder worry writer yard yeah
yes yet yourself quiz quote queen quarter square equal unique liquid squeeze request equip
frequent sequence zero zone size prize lazy crazy freeze puzzle dozen amazing organize horizon
breeze bronze fix mix six wax text extra exact exam explore express extend extreme
index relax complex jump joke juice jacket jungle object adjust injury reject jazz kick
kiss knee knife knock known kept basket broken blanket thick darkness weekend why wave
wash wild wood worth winter swing visit village valley violin ever seven eleven twelve
twenty gray guard guess guide gift glad glass gold golf grab grade grand grass
gather bridge orange orbit ought oven ocean oxygen online puppy
)",
R"(
pepper apple supply suppose upper copper hopper sample unless useful usual sugar survey bundle
tunnel burden hello pillow fellow swallow bottle battle settle three throw thumb thin thousand
mouth length strength night sight bright flight height eight straight motion notion lotion potion
fiction string stretch strike struggle straw stream stress strict whose whale wheel whisper does
goes says makes takes comes sees knows gets gives finds thinks tells becomes shows
leaves feels puts brings begins keeps holds writes stands hears lets means sets meets
runs pays sits speaks lies leads reads grows loses falls sends builds draws breaks
spends cuts rises drives buys wears chooses asks works seems tries calls needs wants
uses helps talks turns starts plays moves lives believes happens provides includes continues learns
changes watches follows stops creates allows adds opens walks wins offers remembers loves considers
appears waits serves dies expects stays reaches kills remains suggests raises passes sells requires
reports decides pulls carries explains hopes develops thanks receives joins agrees supports produces eats
covers catches causes wishes fills dreams laughs smiles worked looked asked helped talked turned
started played moved lived happened walked opened waited served stayed reached passed called needed
wanted used seemed tried showed loved offered appeared expected remained suggested raised required reported
decided pulled carried explained hoped developed thanked received joined agreed supported produced covered caused
wished filled dreamed laughed smiled working looking asking helping talking turning starting playing moving
living happening walking opening waiting serving staying reaching passing calling needing wanting using making
taking coming seeing knowing getting giving finding thinking telling becoming showing leaving putting bringing
beginning keeping holding writing standing hearing letting meaning setting running paying sitting speaking lying
leading reading growing losing falling sending drawing breaking spending cutting rising driving buying wearing
choosing saying trying flying crying dying tying laying praying carrying studying copying applying replying
worrying hurrying marrying burying drying frying words hands minds kinds cards birds roads loads
funds bands lands ends kids beds odds clouds crowds sounds rounds pounds grounds wounds
brands friends trends blends bends seeds feeds weeds deeds speeds items teams rooms terms
forms arms aims sums claims streams systems problems programs storms worms farms harms charms
alarms palms calms realms films bombs combs looks books weeks banks tasks links ranks
marks parks checks tracks blocks clocks drinks sinks blinks winks sparks sharks barks forks
corks clerks desks masks flasks disks risks tusks husks things songs wings rings kings
dogs bags legs bugs logs tags flags drugs eggs hugs mugs rugs jugs tugs
lugs plugs slugs frogs clogs blogs pigs figs wigs digs jobs clubs webs labs
hubs tabs cabs ribs rubs grabs verbs herbs limbs thumbs climbs cubes tubes globes
robes probes tribes bribes vibes bulbs crabs slabs topics basics comics optics ethics metrics
physics plastics classics critics tactics graphics mechanics economics acoustics analytics robotics parts hearts charts
arts carts darts smarts courts sports shorts ports sorts efforts exports imports experts alerts
inserts concerts deserts desserts points joints prints hints tints mints
)",
R"(
scents rents tents vents events parents students clients agents talents patents moments comments elements
garments fragments segments bets nets pets vets jets frets steps chips clips flips grips
slips trips whips ships skips strips dips lips tips rips sips zips hips maps
caps gaps laps naps taps raps traps snaps wraps straps scraps cups pups ups
drops crops props shops chops hops mops pops tops spots plots slots knots shots
pots dots lots bots balls halls malls walls bells cells dolls hills mills pills
bills gills stills skills spills chills drills grills thrills skulls hulls bulls fools pools
tools cools stools schools bowls owls howls growls prowls chiefs beliefs reliefs briefs griefs
roofs proofs cliffs sniffs puffs cuffs bluffs stuffs chefs reefs gulfs wolves elves shelves
halves calves loaves knives wives thieves scarves dwarfs turfs surfs months paths truths deaths
births mouths youths myths baths cloths lengths strengths widths depths heights weights graphs paragraphs
coughs views reviews previews interviews crews brews chews flaws claws jaws laws paws raw
saws straws bows cows rows sows vows lows mows tows glows flows blows slows
snows throws arrows narrows shadows windows pillows hollows borrows sorrows swallows yellows groups soups
loops hoops coops scoops troops swoops heaps leaps reaps cheap sleeps sweeps creeps weeps
peeps beeps seeps stamps lamps camps ramps clamps cramps jumps bumps dumps lumps pumps
humps thumps stumps clumps apples banana lemon lime grape peach pear plum cherry berry
mango melon tomato potato onion garlic carrot celery lettuce spinach cabbage broccoli bean beans
pea peas corn rice pasta noodle noodles bread toast butter cheese milk cream yogurt
egg honey salt flour vinegar sauce soup salad pizza burger sandwich steak chicken turkey
beef pork bacon ham salmon tuna shrimp crab lobster oyster cake pie cookie cookies
candy chocolate donut muffin waffle pancake cereal oatmeal coffee tea soda beer wine cocktail
snack snacks lunch breakfast brunch supper meal meals dish dishes plate bowl spoon fork
mug jar pan pot stove fridge freezer sink faucet counter cabinet shelf drawer stool
sofa couch bench desk lamp mirror rug carpet curtain sheet towel soap shampoo brush
comb toothbrush toothpaste razor tissue napkin broom mop bucket vacuum washer dryer iron hanger
closet attic basement garage porch patio deck lawn fence gate roof chimney brick stone
tile ceiling hallway stairs elevator lobby balcony terrace driveway sidewalk mailbox lock keys shirt
pants jeans skirt dress coat sweater hoodie vest suit tie belt sock socks shoe
shoes boot boots sneaker sneakers sandal hat cap scarf glove gloves pocket button zipper
collar sleeve fabric cotton wool silk linen leather denim nylon shop mall bakery cafe
diner bistro pub motel hostel resort airport harbor port terminal ticket passport luggage suitcase
bag backpack wallet purse coin cash receipt discount sale bargain refund invoice account balance
credit debit loan mortgage rent lease deposit profit margin wage salary bonus pension asset
equity bond fund trade avenue lane alley highway freeway plaza park fountain museum gallery
theater cinema library stadium arena gym pool spa clinic pharmacy
)",
R"(
campus dorm lecture seminar course thesis essay draft poem novel chapter verse editor press
journal column headline sun moon stars planet earth comet meteor galaxy cosmos rocket shuttle
launch radar laser sensor probe signal pulse beam ray glow sky cloud rain storm
thunder lightning gust gale fog mist haze frost snow ice hail flood drought heatwave
climate weather spring autumn lake pond creek brook waterfall bay gulf coast shore beach
sand dune cliff cave canyon gorge ridge peak summit hill slope meadow prairie desert
forest woods grove swamp marsh reef glacier volcano crater lava ash soil mud clay
dust pebble boulder gravel quartz crystal gem jewel diamond ruby emerald pearl amber silver
steel brass zinc tin nickel carbon hydrogen nitrogen helium sodium calcium lithium titanium uranium
silicon leaf branch root trunk bark seed bud bloom petal flower rose lily tulip
daisy orchid cactus moss fern vine bush shrub hedge weed herb mint basil sage
pet cat kitten horse pony cow bull pig sheep lamb goat deer elk moose
bear wolf fox lion tiger leopard cheetah panther zebra giraffe camel rhino hippo monkey
ape gorilla panda koala kangaroo rabbit hare squirrel mouse rat hamster beaver otter badger
raccoon bat mole hedgehog dolphin shark seal walrus penguin eagle hawk falcon owl crow
raven robin sparrow pigeon dove duck goose swan crane stork heron parrot peacock flamingo
rooster hen frog toad turtle lizard snake cobra viper crocodile alligator trout bass cod
eel clam squid octopus jellyfish starfish coral insect ant bee hornet mosquito moth butterfly
beetle cricket spider scorpion worm snail slug forehead eyebrow eyelash eyes ear nose cheek
chin jaw lip tongue tooth teeth neck throat chest rib lung stomach belly waist
hip spine elbow wrist palm nail thigh calf ankle feet heel toe bone muscle
nerve vein artery brain breath sweat tear fitness diet sleep nap awake tired sleepy
hungry thirsty dizzy sore ache fever cough sneeze flu allergy asthma bruise burn scar
rash wound heal cure remedy dose pill tablet capsule syrup vaccine therapy nurse surgeon
dentist checkup joyful cheerful merry sunny proud calm peaceful relaxed safe secure brave bold
eager keen curious alert lively active energetic gentle sweet polite humble honest loyal fair
generous helpful friendly loving caring tender grateful thankful hopeful confident steady focused creative clever
smart wise witty funny humorous playful silly goofy quirky sad gloomy lonely sorry guilty
ashamed scared nervous anxious worried tense stressed angry mad furious annoyed upset bitter jealous
envious greedy selfish rude cruel harsh stern distant shy timid silent bored dull weary
exhausted confused puzzled baffled shocked stunned amazed surprised startled unable passive actual virtual acute
chronic adequate ample ancient annual monthly weekly daily hourly apparent obvious apt aware unaware
awful terrible bare basic brief broad brutal busy capable casual uncertain costly chief civil
classic clean dirty cloudy clumsy coarse smooth rare compact concrete abstract conscious constant content
contrary cool correct cozy crisp crucial crude custom cute damp dry dear decent shallow
dense sparse direct indirect distinct diverse double triple dual sharp
)",
R"(
eastern northern efficient elastic elder elderly elegant empty endless enormous unequal essential eternal odd
vague excellent excess faint unfair false familiar famous fancy far fast slow fat fatal
favorite feeble female male fertile fierce financial flat flexible fluent fluid fond foolish foreign
formal informal former latter fortunate fragile frank fresh stale frigid front rear frozen fruitful
gainful genuine giant global glorious golden gorgeous graceful grave grey grim gross groundless handy
hasty healthy hefty helpless heroic hidden hollow holy horizontal horrible hostile humid hurried ideal
idle illegal illicit immediate immense immune impartial impatient implicit impossible improper impulse inactive inadequate
incapable incident inclined inclusive incoming incomplete incorrect incredible indoor outdoor industrial infant inferior infinite
initial inner outer innocent input insecure instant intact integral intense intensive intent interim interior
internal external intimate invalid invaluable inventive inverse invisible inward outward ironic irregular irrelevant isolated
ivory jagged jolly junior unjust kindly kinetic unknown latest lawful lean legal lengthy lenient
lesser liable liberal lifelong unlikely limber limited linear literal logical loose tight loud soft
lovely lower lucky unlucky lunar lush luxury magic magnetic minor manual marine maritime marked
married massive master maternal mature maximum minimum meager measurable mechanical medieval medium mellow melodic
melting mental merciful mere messy metal metallic metric micro macro mid midnight mighty mild
minimal minus miracle mixed mobile moderate modest moist molecular molten momentary monetary moral mortal
mossy motherly motionless motive motor mounted mournful movable muddy muffled multiple mundane municipal muscular
musical musty mutual mysterious mystic mythical naive narrow nasty native naughty naval nearby neat
necessary needless negative negligent neither net neutral nimble ninth noble nocturnal noisy nominal nonfat
nonlinear nonprofit nonstop normal notable noted noteworthy noticeable novice nuclear null numb numerous nursing
nutty obedient objective obliged obscure observant obsolete occasional occupied offensive offline offset oily okay
older oldest olive omega ominous ongoing onward opaque optical optimal optimistic optional oral orbital
orderly ordinary organic oriented original ornamental orthodox outgoing outlying outspoken oval overall overcast overdue
overhead overland overnight overseas overtime overweight overwhelming owed owing owned packed padded painful painless
pale paltry panoramic parallel paramount paranoid parental partial passionate pastel patchy patent paternal pathetic
patriotic patrol curved rugged steep sloped tilted softly loudly gently roughly barely hardly mostly
partly purely merely truly deeply highly widely closely freely surely safely calmly boldly bravely
proudly gladly sadly sharply swiftly smoothly steadily tightly loosely neatly warmly frankly typically everywhere
anywhere outdoors backward upward downward lengthwise clockwise package packages payload encrypt decrypt lambda async
queue syntax hotfix dashboard glyph pixel output backup unzip sync update upgrade webhook endpoint
callback backlog roadmap workbook squad wiki desktop webcam keyboard touchpad trackpad stylus projector hybrid
dynamic throughput bandwidth advice cohort wisdom anecdote duke skiing submit goodbye aerial cycle popcorn
disrupt podcast armchair inherit debt outvote outback genre algebra inbox jinx bazaar handful growth
warmth chaos birthday advise shipment ethnic gyro alcohol updates disband eavesdrop anecdotal lukewarm radii
submits satisfy gecko sandbox aerobic duo psyche cupcake aqua misread podcasts kidney camcorder outputs
inhabit rhythm doubt outvoted setback enroll ajar flux hubcap tailgate
)",
R"(
hydrate unborn jive naan cookbook mindful newt adjusts dreamt upgrades karaoke withdraw luxurious adverb
advert equipment nutmeg technique technical queued inmate unmask hymn rhyme lyric lyrics mahogany coherent
cohesion yak yam excel objects admin admire updated crossbar disburse jurisdiction emoji emojis witness
airway submerge submitted transfer blissful dwell workout lookout handbag feedback aerosol aerobics buoy quota
cycles psychic upcoming cupcakes plaque aquatic newsroom disrupted wildcard hardcore firmly madness outpost footpath
enhance unhappy banjo defy cavalry rhythmic freshman debts doubts cutback football anyway skyway segment
augment enrich enrage hotdog outdated pajama deluxe outfit restful webcast subconscious cyber tollgate algorithm
railway railways daydream hydrated width midterm inbound rainbow mortgages backbone wildfire goldfish toothpick inputs
unpack adjacent adjusted upgraded upgrading runway chaotic extraordinary withdrew watchdog pathway highways sudoku advised
adviser bike apartment nightmare ethnicity techniques neuron neural kale unmoved alignment exit guys buyer
rhymes myriad tyrant prohibit yank yarn examine exaggerate hazard exceed excels subjects objection vinyl
styles behave behalf admired admirer updating crossbow disbelief projects projected partners neatness hobby ribbon
doorway fairway cynic synonym bulb album submarine submerged satisfied transform dwarf midway kickoff hickory
goodbyes hardback zoo zoom darkly athlete highland aerospace aesthetic quotes cycling cyclist aquarium disregard
classroom antique handcuff broadcast aimless gremlin sadness redness postpone footprint unheard pinhole ninja inject
unify bulky chivalry freshmen debtor subtle softball fastball wayward keyword judgment fragment unreal genres
meltdown countdown majesty pajamas auxiliary outfits outflow soybean payback solemn algebraic nostalgia everyday hydration
midtown bedtime pinball unbroken jiffy jigsaw mortgaged checkbook handfuls dreadful birthplace toothpicks unpaid unplug
adjusting adjective wheeze buzz inwards onwards birthdays withdrawn pathways dishwasher lookup markup tollway bulwark
ivy sawyer eject topmost shipmate chipmunk sunshine moonlight starlight orchard lantern shelter laughter solution
outcome victory progress inspire observe protect publish replace sustain promote recover refresh respect splendid
marvelous radiant serene sturdy vivid workshop
)"
};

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
  words_.reserve(3300);
  for (const auto chunk : kWordChunks) {
    std::istringstream words{std::string(chunk)};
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

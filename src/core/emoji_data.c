#include "core/emoji_data.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

// Sequences that contain invisible code points (U+FE0F variation selector,
// U+200D zero-width joiner, U+20E3 keycap, tag characters, regional
// indicators) are spelled with \u escapes so a reader can see them.
// tests/unit/test_emoji_data.c checks that every entry is exactly one
// grapheme cluster drawn as emoji, and that every name is valid and unique.

#define S EMOJI_CAT_SMILEYS
#define P EMOJI_CAT_PEOPLE
#define N EMOJI_CAT_NATURE
#define F EMOJI_CAT_FOOD
#define A EMOJI_CAT_ACTIVITY
#define T EMOJI_CAT_TRAVEL
#define O EMOJI_CAT_OBJECTS
#define Y EMOJI_CAT_SYMBOLS
#define G EMOJI_CAT_FLAGS

static const EmojiInfo EMOJI_TABLE[] = {
    // --- Smileys & emotion ---
    {"grinning", "😀", S}, {"smiley", "😃", S}, {"smile", "😄", S}, {"grin", "😁", S},
    {"laughing", "😆", S}, {"sweat_smile", "😅", S}, {"rofl", "🤣", S}, {"joy", "😂", S},
    {"slightly_smiling_face", "🙂", S}, {"upside_down_face", "🙃", S}, {"wink", "😉", S},
    {"blush", "😊", S}, {"innocent", "😇", S}, {"smiling_face_with_three_hearts", "🥰", S},
    {"heart_eyes", "😍", S}, {"star_struck", "🤩", S}, {"kissing_heart", "😘", S},
    {"kissing", "😗", S}, {"relaxed", "☺️", S}, {"kissing_closed_eyes", "😚", S},
    {"kissing_smiling_eyes", "😙", S}, {"yum", "😋", S}, {"stuck_out_tongue", "😛", S},
    {"stuck_out_tongue_winking_eye", "😜", S}, {"zany_face", "🤪", S},
    {"stuck_out_tongue_closed_eyes", "😝", S}, {"money_mouth_face", "🤑", S}, {"hugs", "🤗", S},
    {"hand_over_mouth", "🤭", S}, {"shushing_face", "🤫", S}, {"thinking", "🤔", S},
    {"zipper_mouth_face", "🤐", S}, {"raised_eyebrow", "🤨", S}, {"neutral_face", "😐", S},
    {"expressionless", "😑", S}, {"no_mouth", "😶", S}, {"smirk", "😏", S}, {"unamused", "😒", S},
    {"roll_eyes", "🙄", S}, {"grimacing", "😬", S}, {"lying_face", "🤥", S}, {"relieved", "😌", S},
    {"pensive", "😔", S}, {"sleepy", "😪", S}, {"drooling_face", "🤤", S}, {"sleeping", "😴", S},
    {"mask", "😷", S}, {"face_with_thermometer", "🤒", S}, {"face_with_head_bandage", "🤕", S},
    {"nauseated_face", "🤢", S}, {"vomiting_face", "🤮", S}, {"sneezing_face", "🤧", S},
    {"hot_face", "🥵", S}, {"cold_face", "🥶", S}, {"woozy_face", "🥴", S}, {"dizzy_face", "😵", S},
    {"exploding_head", "🤯", S}, {"cowboy_hat_face", "🤠", S}, {"partying_face", "🥳", S},
    {"sunglasses", "😎", S}, {"nerd_face", "🤓", S}, {"monocle_face", "🧐", S},
    {"confused", "😕", S}, {"worried", "😟", S}, {"slightly_frowning_face", "🙁", S},
    {"frowning_face", "☹️", S}, {"open_mouth", "😮", S}, {"hushed", "😯", S},
    {"astonished", "😲", S}, {"flushed", "😳", S}, {"pleading_face", "🥺", S},
    {"frowning", "😦", S}, {"anguished", "😧", S}, {"fearful", "😨", S}, {"cold_sweat", "😰", S},
    {"disappointed_relieved", "😥", S}, {"cry", "😢", S}, {"sob", "😭", S}, {"scream", "😱", S},
    {"confounded", "😖", S}, {"persevere", "😣", S}, {"disappointed", "😞", S}, {"sweat", "😓", S},
    {"weary", "😩", S}, {"tired_face", "😫", S}, {"yawning_face", "🥱", S}, {"triumph", "😤", S},
    {"rage", "😡", S}, {"angry", "😠", S}, {"cursing_face", "🤬", S}, {"smiling_imp", "😈", S},
    {"imp", "👿", S}, {"skull", "💀", S}, {"poop", "💩", S}, {"clown_face", "🤡", S},
    {"ghost", "👻", S}, {"alien", "👽", S}, {"robot", "🤖", S}, {"see_no_evil", "🙈", S},
    {"hear_no_evil", "🙉", S}, {"speak_no_evil", "🙊", S}, {"heart", "❤️", S},
    {"orange_heart", "🧡", S}, {"yellow_heart", "💛", S}, {"green_heart", "💚", S},
    {"blue_heart", "💙", S}, {"purple_heart", "💜", S}, {"black_heart", "🖤", S},
    {"white_heart", "🤍", S}, {"broken_heart", "💔", S}, {"two_hearts", "💕", S},
    {"sparkling_heart", "💖", S}, {"heart_on_fire", "❤️‍\U0001F525", S},
    {"mending_heart", "❤️‍\U0001FA79", S}, {"100", "💯", S}, {"anger", "💢", S},
    {"boom", "💥", S}, {"dizzy", "💫", S}, {"sweat_drops", "💦", S}, {"zzz", "💤", S},

    // --- People & body ---
    {"wave", "👋", P}, {"raised_back_of_hand", "🤚", P}, {"raised_hand", "✋", P},
    {"vulcan_salute", "🖖", P}, {"ok_hand", "👌", P}, {"pinched_fingers", "🤌", P},
    {"pinching_hand", "🤏", P}, {"v", "✌️", P}, {"crossed_fingers", "🤞", P},
    {"love_you_gesture", "🤟", P}, {"metal", "🤘", P}, {"call_me_hand", "🤙", P},
    {"point_left", "👈", P}, {"point_right", "👉", P}, {"point_up_2", "👆", P},
    {"point_down", "👇", P}, {"point_up", "☝️", P}, {"+1", "👍", P}, {"-1", "👎", P},
    {"fist", "✊", P}, {"facepunch", "👊", P}, {"clap", "👏", P}, {"raised_hands", "🙌", P},
    {"open_hands", "👐", P}, {"palms_up_together", "🤲", P}, {"handshake", "🤝", P},
    {"pray", "🙏", P}, {"writing_hand", "✍️", P}, {"muscle", "💪", P},
    {"thumbsup_medium", "\U0001F44D\U0001F3FD", P}, {"wave_dark", "\U0001F44B\U0001F3FF", P},
    {"eyes", "👀", P}, {"eye", "\U0001F441️", P}, {"brain", "🧠", P}, {"tongue", "👅", P},
    {"lips", "👄", P}, {"baby", "👶", P}, {"boy", "👦", P}, {"girl", "👧", P}, {"man", "👨", P},
    {"woman", "👩", P}, {"older_man", "👴", P}, {"older_woman", "👵", P},
    {"person_shrugging", "🤷", P}, {"person_facepalming", "🤦", P}, {"raising_hand", "🙋", P},
    {"bow", "🙇", P}, {"ninja", "🥷", P}, {"santa", "🎅", P}, {"superhero", "🦸", P},
    {"mage", "🧙", P}, {"zombie", "🧟", P}, {"dancer", "💃", P}, {"man_dancing", "🕺", P},
    {"runner", "🏃", P}, {"walking", "🚶", P}, {"family", "👪", P},
    {"family_man_woman_girl_boy", "\U0001F468‍\U0001F469‍\U0001F467‍\U0001F466", P},
    {"couple_with_heart", "💑", P}, {"technologist", "\U0001F9D1‍\U0001F4BB", P},
    {"astronaut", "\U0001F9D1‍\U0001F680", P}, {"scientist", "\U0001F9D1‍\U0001F52C", P},
    {"artist", "\U0001F9D1‍\U0001F3A8", P}, {"cook", "\U0001F9D1‍\U0001F373", P},
    {"firefighter", "\U0001F9D1‍\U0001F692", P},

    // --- Animals & nature ---
    {"dog", "🐶", N}, {"cat", "🐱", N}, {"mouse", "🐭", N}, {"hamster", "🐹", N},
    {"rabbit", "🐰", N}, {"fox_face", "🦊", N}, {"bear", "🐻", N}, {"panda_face", "🐼", N},
    {"koala", "🐨", N}, {"tiger", "🐯", N}, {"lion", "🦁", N}, {"cow", "🐮", N}, {"pig", "🐷", N},
    {"frog", "🐸", N}, {"monkey_face", "🐵", N}, {"chicken", "🐔", N}, {"penguin", "🐧", N},
    {"bird", "🐦", N}, {"baby_chick", "🐤", N}, {"eagle", "🦅", N}, {"duck", "🦆", N},
    {"owl", "🦉", N}, {"bat", "🦇", N}, {"wolf", "🐺", N}, {"horse", "🐴", N},
    {"unicorn", "🦄", N}, {"bee", "🐝", N}, {"bug", "🐛", N}, {"butterfly", "🦋", N},
    {"snail", "🐌", N}, {"beetle", "🐞", N}, {"ant", "🐜", N}, {"spider", "\U0001F577️", N},
    {"turtle", "🐢", N}, {"snake", "🐍", N}, {"lizard", "🦎", N}, {"t-rex", "🦖", N},
    {"sauropod", "🦕", N}, {"octopus", "🐙", N}, {"squid", "🦑", N}, {"crab", "🦀", N},
    {"tropical_fish", "🐠", N}, {"fish", "🐟", N}, {"dolphin", "🐬", N}, {"whale", "🐳", N},
    {"shark", "🦈", N}, {"crocodile", "🐊", N}, {"elephant", "🐘", N}, {"giraffe", "🦒", N},
    {"camel", "🐫", N}, {"kangaroo", "🦘", N}, {"sloth", "🦥", N}, {"otter", "🦦", N},
    {"parrot", "🦜", N}, {"flamingo", "🦩", N}, {"peacock", "🦚", N}, {"hedgehog", "🦔", N},
    {"bouquet", "💐", N}, {"cherry_blossom", "🌸", N}, {"rose", "🌹", N}, {"sunflower", "🌻", N},
    {"tulip", "🌷", N}, {"seedling", "🌱", N}, {"evergreen_tree", "🌲", N},
    {"deciduous_tree", "🌳", N}, {"palm_tree", "🌴", N}, {"cactus", "🌵", N}, {"herb", "🌿", N},
    {"four_leaf_clover", "🍀", N}, {"maple_leaf", "🍁", N}, {"fallen_leaf", "🍂", N},
    {"mushroom", "🍄", N}, {"earth_americas", "🌎", N}, {"full_moon", "🌕", N},
    {"new_moon", "🌑", N}, {"crescent_moon", "🌙", N}, {"sunny", "☀️", N},
    {"star", "⭐", N}, {"star2", "🌟", N}, {"sparkles", "✨", N}, {"zap", "⚡", N},
    {"fire", "🔥", N}, {"rainbow", "🌈", N}, {"cloud", "☁️", N},
    {"snowflake", "❄️", N}, {"snowman", "⛄", N}, {"droplet", "💧", N},
    {"ocean", "🌊", N}, {"tornado", "\U0001F32A️", N}, {"umbrella", "☔", N},

    // --- Food & drink ---
    {"apple", "🍎", F}, {"green_apple", "🍏", F}, {"pear", "🍐", F}, {"tangerine", "🍊", F},
    {"lemon", "🍋", F}, {"banana", "🍌", F}, {"watermelon", "🍉", F}, {"grapes", "🍇", F},
    {"strawberry", "🍓", F}, {"blueberries", "🫐", F}, {"cherries", "🍒", F}, {"peach", "🍑", F},
    {"mango", "🥭", F}, {"pineapple", "🍍", F}, {"coconut", "🥥", F}, {"kiwi_fruit", "🥝", F},
    {"tomato", "🍅", F}, {"avocado", "🥑", F}, {"eggplant", "🍆", F}, {"carrot", "🥕", F},
    {"corn", "🌽", F}, {"hot_pepper", "\U0001F336️", F}, {"broccoli", "🥦", F},
    {"potato", "🥔", F}, {"bread", "🍞", F}, {"croissant", "🥐", F}, {"cheese", "🧀", F},
    {"egg", "🥚", F}, {"bacon", "🥓", F}, {"pancakes", "🥞", F}, {"hamburger", "🍔", F},
    {"fries", "🍟", F}, {"pizza", "🍕", F}, {"hotdog", "🌭", F}, {"sandwich", "🥪", F},
    {"taco", "🌮", F}, {"burrito", "🌯", F}, {"popcorn", "🍿", F}, {"sushi", "🍣", F},
    {"ramen", "🍜", F}, {"spaghetti", "🍝", F}, {"rice", "🍚", F}, {"curry", "🍛", F},
    {"dumpling", "🥟", F}, {"icecream", "🍦", F}, {"doughnut", "🍩", F}, {"cookie", "🍪", F},
    {"birthday", "🎂", F}, {"cake", "🍰", F}, {"cupcake", "🧁", F}, {"chocolate_bar", "🍫", F},
    {"candy", "🍬", F}, {"lollipop", "🍭", F}, {"honey_pot", "🍯", F}, {"coffee", "☕", F},
    {"tea", "🍵", F}, {"beer", "🍺", F}, {"beers", "🍻", F}, {"wine_glass", "🍷", F},
    {"cocktail", "🍸", F}, {"tropical_drink", "🍹", F}, {"champagne", "🍾", F},
    {"clinking_glasses", "🥂", F}, {"milk_glass", "🥛", F}, {"cup_with_straw", "🥤", F},
    {"bubble_tea", "🧋", F},

    // --- Activities ---
    {"soccer", "⚽", A}, {"basketball", "🏀", A}, {"football", "🏈", A}, {"baseball", "⚾", A},
    {"tennis", "🎾", A}, {"volleyball", "🏐", A}, {"rugby_football", "🏉", A}, {"8ball", "🎱", A},
    {"ping_pong", "🏓", A}, {"badminton", "🏸", A}, {"ice_hockey", "🏒", A}, {"golf", "⛳", A},
    {"bow_and_arrow", "🏹", A}, {"fishing_pole_and_fish", "🎣", A}, {"boxing_glove", "🥊", A},
    {"martial_arts_uniform", "🥋", A}, {"skateboard", "🛹", A}, {"ski", "🎿", A},
    {"trophy", "🏆", A}, {"medal_sports", "🏅", A}, {"1st_place_medal", "🥇", A},
    {"2nd_place_medal", "🥈", A}, {"3rd_place_medal", "🥉", A}, {"tada", "🎉", A},
    {"confetti_ball", "🎊", A}, {"balloon", "🎈", A}, {"gift", "🎁", A}, {"ribbon", "🎀", A},
    {"art", "🎨", A}, {"performing_arts", "🎭", A}, {"microphone", "🎤", A},
    {"headphones", "🎧", A}, {"musical_note", "🎵", A}, {"notes", "🎶", A}, {"guitar", "🎸", A},
    {"musical_keyboard", "🎹", A}, {"trumpet", "🎺", A}, {"violin", "🎻", A}, {"drum", "🥁", A},
    {"video_game", "🎮", A}, {"joystick", "\U0001F579️", A}, {"game_die", "🎲", A},
    {"jigsaw", "🧩", A}, {"chess_pawn", "♟️", A}, {"dart", "🎯", A},
    {"bowling", "🎳", A}, {"clapper", "🎬", A}, {"ticket", "🎫", A},

    // --- Travel & places ---
    {"car", "🚗", T}, {"taxi", "🚕", T}, {"bus", "🚌", T}, {"racing_car", "\U0001F3CE️", T},
    {"police_car", "🚓", T}, {"ambulance", "🚑", T}, {"fire_engine", "🚒", T}, {"truck", "🚚", T},
    {"tractor", "🚜", T}, {"bike", "🚲", T}, {"motorcycle", "\U0001F3CD️", T},
    {"train", "🚆", T}, {"steam_locomotive", "🚂", T}, {"metro", "🚇", T},
    {"airplane", "✈️", T}, {"rocket", "🚀", T}, {"flying_saucer", "🛸", T},
    {"helicopter", "🚁", T}, {"boat", "⛵", T}, {"ship", "🚢", T}, {"anchor", "⚓", T},
    {"construction", "🚧", T}, {"fuelpump", "⛽", T}, {"rotating_light", "🚨", T},
    {"vertical_traffic_light", "🚦", T}, {"world_map", "\U0001F5FA️", T},
    {"mountain", "⛰️", T}, {"volcano", "🌋", T}, {"camping", "\U0001F3D5️", T},
    {"beach_umbrella", "\U0001F3D6️", T}, {"desert", "\U0001F3DC️", T},
    {"house", "🏠", T}, {"office", "🏢", T}, {"hospital", "🏥", T}, {"school", "🏫", T},
    {"castle", "🏰", T}, {"stadium", "\U0001F3DF️", T}, {"statue_of_liberty", "🗽", T},
    {"tokyo_tower", "🗼", T}, {"moyai", "🗿", T}, {"night_with_stars", "🌃", T},
    {"city_sunset", "🌆", T}, {"sunrise", "🌅", T}, {"globe_with_meridians", "🌐", T},
    {"milky_way", "🌌", T},

    // --- Objects ---
    {"watch", "⌚", O}, {"iphone", "📱", O}, {"computer", "💻", O},
    {"keyboard", "⌨️", O}, {"desktop_computer", "\U0001F5A5️", O},
    {"printer", "\U0001F5A8️", O}, {"computer_mouse", "\U0001F5B1️", O},
    {"floppy_disk", "💾", O}, {"cd", "💿", O}, {"camera", "📷", O}, {"video_camera", "📹", O},
    {"movie_camera", "🎥", O}, {"tv", "📺", O}, {"radio", "📻", O},
    {"telephone_receiver", "📞", O}, {"battery", "🔋", O}, {"electric_plug", "🔌", O},
    {"bulb", "💡", O}, {"flashlight", "🔦", O}, {"candle", "\U0001F56F️", O},
    {"money_with_wings", "💸", O}, {"dollar", "💵", O}, {"moneybag", "💰", O},
    {"credit_card", "💳", O}, {"gem", "💎", O}, {"wrench", "🔧", O}, {"hammer", "🔨", O},
    {"hammer_and_wrench", "\U0001F6E0️", O}, {"gear", "⚙️", O},
    {"nut_and_bolt", "🔩", O}, {"link", "🔗", O}, {"toolbox", "🧰", O}, {"magnet", "🧲", O},
    {"scissors", "✂️", O}, {"lock", "🔒", O}, {"unlock", "🔓", O}, {"key", "🔑", O},
    {"old_key", "\U0001F5DD️", O}, {"shield", "\U0001F6E1️", O}, {"mag", "🔍", O},
    {"telescope", "🔭", O}, {"microscope", "🔬", O}, {"test_tube", "🧪", O}, {"dna", "🧬", O},
    {"pill", "💊", O}, {"syringe", "💉", O}, {"envelope", "✉️", O}, {"email", "📧", O},
    {"inbox_tray", "📥", O}, {"outbox_tray", "📤", O}, {"package", "📦", O},
    {"mailbox", "📫", O}, {"memo", "📝", O}, {"pencil2", "✏️", O},
    {"pen", "\U0001F58A️", O}, {"paperclip", "📎", O}, {"pushpin", "📌", O},
    {"calendar", "📆", O}, {"clipboard", "📋", O}, {"file_folder", "📁", O},
    {"chart_with_upwards_trend", "📈", O}, {"chart_with_downwards_trend", "📉", O},
    {"bar_chart", "📊", O}, {"books", "📚", O}, {"book", "📖", O}, {"bookmark", "🔖", O},
    {"newspaper", "📰", O}, {"label", "\U0001F3F7️", O}, {"hourglass", "⌛", O},
    {"alarm_clock", "⏰", O}, {"stopwatch", "⏱️", O}, {"bell", "🔔", O},
    {"no_bell", "🔕", O}, {"loudspeaker", "📢", O}, {"mega", "📣", O},
    {"speech_balloon", "💬", O}, {"thought_balloon", "💭", O},
    {"wastebasket", "\U0001F5D1️", O}, {"bomb", "💣", O}, {"crystal_ball", "🔮", O},
    {"teddy_bear", "🧸", O}, {"shopping_cart", "🛒", O}, {"door", "🚪", O},
    {"bed", "\U0001F6CF️", O}, {"toilet", "🚽", O}, {"shower", "🚿", O}, {"soap", "🧼", O},
    {"sponge", "🧽", O}, {"broom", "🧹", O}, {"basket", "🧺", O}, {"coffin", "⚰️", O},
    {"crown", "👑", O}, {"eyeglasses", "👓", O}, {"dark_sunglasses", "\U0001F576️", O},
    {"necktie", "👔", O}, {"shirt", "👕", O}, {"jeans", "👖", O}, {"dress", "👗", O},
    {"backpack", "🎒", O}, {"briefcase", "💼", O}, {"high_heel", "👠", O},
    {"mans_shoe", "👞", O}, {"tophat", "🎩", O}, {"lipstick", "💄", O}, {"ring", "💍", O},

    // --- Symbols ---
    {"white_check_mark", "✅", Y}, {"heavy_check_mark", "✔️", Y},
    {"ballot_box_with_check", "☑️", Y}, {"x", "❌", Y},
    {"negative_squared_cross_mark", "❎", Y}, {"heavy_plus_sign", "➕", Y},
    {"heavy_minus_sign", "➖", Y}, {"heavy_division_sign", "➗", Y}, {"question", "❓", Y},
    {"grey_question", "❔", Y}, {"exclamation", "❗", Y}, {"grey_exclamation", "❕", Y},
    {"bangbang", "‼️", Y}, {"interrobang", "⁉️", Y},
    {"warning", "⚠️", Y}, {"no_entry", "⛔", Y}, {"no_entry_sign", "🚫", Y},
    {"stop_sign", "🛑", Y}, {"recycle", "♻️", Y}, {"infinity", "♾️", Y},
    {"copyright", "©️", Y}, {"registered", "®️", Y},
    {"tm", "™️", Y}, {"arrow_up", "⬆️", Y}, {"arrow_down", "⬇️", Y},
    {"arrow_left", "⬅️", Y}, {"arrow_right", "➡️", Y},
    {"arrows_counterclockwise", "🔄", Y}, {"back", "🔙", Y}, {"end", "🔚", Y}, {"on", "🔛", Y},
    {"soon", "🔜", Y}, {"top", "🔝", Y}, {"new", "🆕", Y}, {"free", "🆓", Y}, {"up", "🆙", Y},
    {"cool", "🆒", Y}, {"ok", "🆗", Y}, {"sos", "🆘", Y}, {"red_circle", "🔴", Y},
    {"orange_circle", "🟠", Y}, {"yellow_circle", "🟡", Y}, {"green_circle", "🟢", Y},
    {"large_blue_circle", "🔵", Y}, {"purple_circle", "🟣", Y}, {"black_circle", "⚫", Y},
    {"white_circle", "⚪", Y}, {"red_square", "🟥", Y}, {"green_square", "🟩", Y},
    {"blue_square", "🟦", Y}, {"large_orange_diamond", "🔶", Y}, {"large_blue_diamond", "🔷", Y},
    {"small_red_triangle", "🔺", Y}, {"peace_symbol", "☮️", Y},
    {"yin_yang", "☯️", Y}, {"atom_symbol", "⚛️", Y},
    {"star_of_david", "✡️", Y}, {"om", "\U0001F549️", Y},
    {"wheel_of_dharma", "☸️", Y}, {"latin_cross", "✝️", Y},
    {"star_and_crescent", "☪️", Y}, {"aries", "♈", Y},
    {"zero", "0️⃣", Y}, {"one", "1️⃣", Y}, {"two", "2️⃣", Y},
    {"three", "3️⃣", Y}, {"four", "4️⃣", Y}, {"five", "5️⃣", Y},
    {"six", "6️⃣", Y}, {"seven", "7️⃣", Y}, {"eight", "8️⃣", Y},
    {"nine", "9️⃣", Y}, {"keycap_ten", "🔟", Y}, {"hash", "#️⃣", Y},
    {"asterisk", "*️⃣", Y}, {"abc", "🔤", Y},
    {"information_source", "ℹ️", Y}, {"musical_score", "🎼", Y},

    // --- Flags (regional-indicator pairs and tag sequences) ---
    {"checkered_flag", "🏁", G}, {"triangular_flag_on_post", "🚩", G},
    {"white_flag", "\U0001F3F3️", G}, {"black_flag", "🏴", G},
    {"rainbow_flag", "\U0001F3F3️‍\U0001F308", G},
    {"pirate_flag", "\U0001F3F4‍☠️", G},
    {"flag-br", "\U0001F1E7\U0001F1F7", G}, {"flag-us", "\U0001F1FA\U0001F1F8", G},
    {"flag-gb", "\U0001F1EC\U0001F1E7", G}, {"flag-fr", "\U0001F1EB\U0001F1F7", G},
    {"flag-de", "\U0001F1E9\U0001F1EA", G}, {"flag-it", "\U0001F1EE\U0001F1F9", G},
    {"flag-es", "\U0001F1EA\U0001F1F8", G}, {"flag-pt", "\U0001F1F5\U0001F1F9", G},
    {"flag-jp", "\U0001F1EF\U0001F1F5", G}, {"flag-kr", "\U0001F1F0\U0001F1F7", G},
    {"flag-cn", "\U0001F1E8\U0001F1F3", G}, {"flag-in", "\U0001F1EE\U0001F1F3", G},
    {"flag-ca", "\U0001F1E8\U0001F1E6", G}, {"flag-mx", "\U0001F1F2\U0001F1FD", G},
    {"flag-ar", "\U0001F1E6\U0001F1F7", G}, {"flag-au", "\U0001F1E6\U0001F1FA", G},
    {"flag-nl", "\U0001F1F3\U0001F1F1", G}, {"flag-se", "\U0001F1F8\U0001F1EA", G},
    {"flag-no", "\U0001F1F3\U0001F1F4", G}, {"flag-ua", "\U0001F1FA\U0001F1E6", G},
    {"flag-il", "\U0001F1EE\U0001F1F1", G}, {"flag-za", "\U0001F1FF\U0001F1E6", G},
    {"flag-ng", "\U0001F1F3\U0001F1EC", G}, {"flag-eg", "\U0001F1EA\U0001F1EC", G},
    {"flag-eu", "\U0001F1EA\U0001F1FA", G}, {"united_nations", "\U0001F1FA\U0001F1F3", G},
    {"flag-england", "\U0001F3F4\U000E0067\U000E0062\U000E0065\U000E006E\U000E0067\U000E007F", G},
    {"flag-scotland", "\U0001F3F4\U000E0067\U000E0062\U000E0073\U000E0063\U000E0074\U000E007F", G},
};

#undef S
#undef P
#undef N
#undef F
#undef A
#undef T
#undef O
#undef Y
#undef G

#define EMOJI_TABLE_COUNT (sizeof(EMOJI_TABLE) / sizeof(EMOJI_TABLE[0]))

static const char *const CATEGORY_LABELS[EMOJI_CAT_COUNT] = {
    [EMOJI_CAT_SMILEYS] = "Smileys",   [EMOJI_CAT_PEOPLE] = "People",
    [EMOJI_CAT_NATURE] = "Nature",     [EMOJI_CAT_FOOD] = "Food",
    [EMOJI_CAT_ACTIVITY] = "Activity", [EMOJI_CAT_TRAVEL] = "Travel",
    [EMOJI_CAT_OBJECTS] = "Objects",   [EMOJI_CAT_SYMBOLS] = "Symbols",
    [EMOJI_CAT_FLAGS] = "Flags",
};

// Table indexes sorted by name, built once (thread-safe) for binary search.
static uint16_t g_sorted[EMOJI_TABLE_COUNT];
static pthread_once_t g_sorted_once = PTHREAD_ONCE_INIT;

static int emoji_compare_names(const void *a, const void *b) {
    const EmojiInfo *ea = &EMOJI_TABLE[*(const uint16_t *)a];
    const EmojiInfo *eb = &EMOJI_TABLE[*(const uint16_t *)b];
    return strcmp(ea->name, eb->name);
}

static void emoji_build_index(void) {
    for (size_t i = 0; i < EMOJI_TABLE_COUNT; i++) {
        g_sorted[i] = (uint16_t)i;
    }
    qsort(g_sorted, EMOJI_TABLE_COUNT, sizeof(g_sorted[0]), emoji_compare_names);
}

size_t emoji_count(void) {
    return EMOJI_TABLE_COUNT;
}

const EmojiInfo *emoji_at(size_t index) {
    return (index < EMOJI_TABLE_COUNT) ? &EMOJI_TABLE[index] : NULL;
}

// strcmp-style comparison of a length-tracked slice with a C string.
static int emoji_compare_slice(StrSlice a, const char *b) {
    size_t b_len = strlen(b);
    size_t n = (a.len < b_len) ? a.len : b_len;
    int c = memcmp(a.ptr, b, n);
    if (c != 0) {
        return c;
    }
    return (a.len < b_len) ? -1 : ((a.len > b_len) ? 1 : 0);
}

int32_t emoji_find(StrSlice name) {
    if (!emoji_name_is_valid(name)) {
        return -1;
    }
    pthread_once(&g_sorted_once, emoji_build_index);
    size_t lo = 0;
    size_t hi = EMOJI_TABLE_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        int c = emoji_compare_slice(name, EMOJI_TABLE[g_sorted[mid]].name);
        if (c == 0) {
            return (int32_t)g_sorted[mid];
        }
        if (c < 0) {
            hi = mid;
        } else {
            lo = mid + 1u;
        }
    }
    return -1;
}

const char *emoji_category_label(EmojiCategory category) {
    return ((unsigned)category < (unsigned)EMOJI_CAT_COUNT) ? CATEGORY_LABELS[category] : "";
}

bool emoji_name_is_valid(StrSlice name) {
    if (name.ptr == NULL || name.len == 0 || name.len > EMOJI_MAX_NAME_BYTES) {
        return false;
    }
    for (size_t i = 0; i < name.len; i++) {
        char c = name.ptr[i];
        bool is_ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '+' ||
                     c == '-';
        if (!is_ok) {
            return false;
        }
    }
    return true;
}

bool emote_name_is_valid(StrSlice name) {
    return emoji_name_is_valid(name) && emoji_find(name) < 0;
}

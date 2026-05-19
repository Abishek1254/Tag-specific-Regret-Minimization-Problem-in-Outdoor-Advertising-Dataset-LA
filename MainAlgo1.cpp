#include <iostream>
#include <fstream>
#include <sstream>
#include <vector>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <random>
#include <cfloat>
#include <chrono>

using namespace std;

static mt19937 rng(random_device{}());

/* ============================================================
 DATA STRUCTURES
 ============================================================ */

// Advertiser
struct Advertiser
{
    int id;
    double demand;
    double payment;
    double ratio;
    vector<int> tagSet;
};

// Billboard Slot
struct BillboardSlot
{
    int b_id;
    double influence;
    double cost;
};

// User → Billboard Influence: Pr(u, b)
unordered_map<int, unordered_map<int, double>> userBillboardInf;

// user -> billboard -> tag -> probability
unordered_map<int,
              unordered_map<int,
                            unordered_map<int, double>>>
    userBBTagInf;

// user -> tag -> probability
unordered_map<int, unordered_map<int, double>> userTagInf;

// BB slot -> base influence
unordered_map<int, double> bbInf;

// BB slot -> cost
unordered_map<int, double> bbCost;

double totalUnsatisfiedRegret = 0.0;
double totalExcessiveRegret = 0.0;
int fullySatisfiedAdvertisers = 0;

#include <random>

/* ============================================================
 UTILITIES
 ============================================================ */

// Encode (billboard, tag) into single key
long long encodeBT(int b, int t)
{
    return (static_cast<long long>(b) << 32) | t;
}

// Trim helper
string trim(const string &s)
{
    size_t l = s.find_first_not_of(" \t\r\n");
    size_t r = s.find_last_not_of(" \t\r\n");
    return (l == string::npos) ? "" : s.substr(l, r - l + 1);
}

/* ============================================================
 LOADERS
 ============================================================ */

// Load Advertisers
vector<Advertiser> loadAdvertisers(const string &filename)
{
    ifstream fin(filename);
    if (!fin.is_open())
    {
        throw runtime_error("Could not open advertiser file");
    }

    vector<Advertiser> advertisers;
    string line;

    // Skip header
    getline(fin, line);

    while (getline(fin, line))
    {
        if (line.empty())
            continue;

        Advertiser adv;
        string tagStr;

        stringstream ss(line);
        string token;

        // Id
        getline(ss, token, ',');
        adv.id = stoi(token);

        // demand
        getline(ss, token, ',');
        adv.demand = stod(token);

        // payment
        getline(ss, token, ',');
        adv.payment = stod(token);

        // ratio
        getline(ss, token, ',');
        adv.ratio = stod(token);

        // Tag column (quoted)
        getline(ss, tagStr);

        // ---- Clean tag string ----
        // Remove quotes
        tagStr.erase(remove(tagStr.begin(), tagStr.end(), '"'), tagStr.end());

        // Remove [ ]
        tagStr.erase(remove(tagStr.begin(), tagStr.end(), '['), tagStr.end());
        tagStr.erase(remove(tagStr.begin(), tagStr.end(), ']'), tagStr.end());

        // Split tags
        stringstream ts(tagStr);
        while (getline(ts, token, ','))
        {
            token.erase(remove_if(token.begin(), token.end(), ::isspace), token.end());
            if (!token.empty())
            {
                adv.tagSet.push_back(stoi(token));
            }
        }

        advertisers.push_back(adv);
    }

    fin.close();
    return advertisers;
}

// Load Billboard Slots
vector<BillboardSlot> loadBillboards(const string &file)
{
    ifstream fin(file);
    if (!fin.is_open())
    {
        throw runtime_error("Cannot open billboard file");
    }

    vector<BillboardSlot> slots;
    string line;

    // Skip header
    getline(fin, line);

    while (getline(fin, line))
    {
        if (line.empty())
            continue;

        stringstream ss(line);
        string token;

        BillboardSlot b;

        // Read only B_id
        getline(ss, token, ',');
        b.b_id = stoi(token);

        slots.push_back(b);
    }

    return slots;
}

void loadUserTagInfluence(const string &file)
{
    ifstream fin(file);
    if (!fin.is_open())
        throw runtime_error("Cannot open user-tag influence file");

    userTagInf.clear();

    string line;
    getline(fin, line); // skip header

    int parsed = 0;

    while (getline(fin, line))
    {
        if (line.empty())
            continue;

        size_t comma = line.find(',');
        if (comma == string::npos)
            continue;

        int user = stoi(line.substr(0, comma));
        string mapStr = line.substr(comma + 1);

        // Remove quotes
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '"'), mapStr.end());

        // Remove braces
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '{'), mapStr.end());
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '}'), mapStr.end());

        stringstream ss(mapStr);
        string token;

        while (getline(ss, token, ','))
        {
            size_t colon = token.find(':');
            if (colon == string::npos)
                continue;

            string key = token.substr(0, colon);
            string val = token.substr(colon + 1);

            // Trim spaces
            key.erase(remove_if(key.begin(), key.end(), ::isspace), key.end());
            val.erase(remove_if(val.begin(), val.end(), ::isspace), val.end());

            // Skip Dummy
            if (key.find("Dummy") != string::npos)
                continue;

            int tag = stoi(key);
            double prob = stod(val);

            userTagInf[user][tag] = prob;
            parsed++;
        }
    }

    fin.close();

    cout << "PARSED (user,tag) entries = " << parsed << endl;
    cout << "USERS LOADED = " << userTagInf.size() << endl;
}

void loadUserBillboardInf(const string &file)
{
    ifstream fin(file);
    if (!fin.is_open())
    {
        throw runtime_error("Cannot open user-billboard influence file");
    }

    string line;
    getline(fin, line); // skip header

    while (getline(fin, line))
    {
        if (line.empty())
            continue;

        stringstream ss(line);
        string token;

        // UserId
        getline(ss, token, ',');
        int user = stoi(token);

        // Entire map string (quoted)
        string mapStr;
        getline(ss, mapStr);

        // Remove quotes
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '"'), mapStr.end());

        // Remove outer braces { }
        if (mapStr.size() >= 2)
            mapStr = mapStr.substr(1, mapStr.size() - 2);

        // Split entries by comma
        stringstream ms(mapStr);
        while (getline(ms, token, ','))
        {
            if (token.find(':') == string::npos)
                continue;

            int b;
            double val;

            // token example: "2236: 0.07072541336136862"
            sscanf(token.c_str(), "%d : %lf", &b, &val);

            userBillboardInf[user][b] = val;
        }
    }
}

void loadUserBillboardTagInf(const string &file)
{
    ifstream fin(file);
    if (!fin.is_open())
        throw runtime_error("Cannot open user-billboard-tag file");

    userBBTagInf.clear();

    string line;
    getline(fin, line); // skip header

    int parsed = 0;

    while (getline(fin, line))
    {
        if (line.empty())
            continue;

        // Split UserId and rest
        size_t comma = line.find(',');
        if (comma == string::npos)
            continue;

        int user = stoi(line.substr(0, comma));
        string mapStr = line.substr(comma + 1);

        // Remove quotes
        mapStr.erase(remove(mapStr.begin(), mapStr.end(), '"'), mapStr.end());

        // Now scan for patterns {b, t}: value
        size_t pos = 0;
        while (true)
        {
            size_t l = mapStr.find('{', pos);
            if (l == string::npos)
                break;

            size_t r = mapStr.find('}', l);
            if (r == string::npos)
                break;

            string inside = mapStr.substr(l + 1, r - l - 1);
            // inside = "2236, 6"

            size_t colon = mapStr.find(':', r);
            if (colon == string::npos)
                break;

            size_t nextComma = mapStr.find(',', colon);
            string valStr =
                (nextComma == string::npos)
                    ? mapStr.substr(colon + 1)
                    : mapStr.substr(colon + 1, nextComma - colon - 1);

            int b, t;
            double v;

            if (sscanf(inside.c_str(), "%d%*[, ]%d", &b, &t) == 2 &&
                sscanf(valStr.c_str(), "%lf", &v) == 1)
            {
                userBBTagInf[user][b][t] = v;
                parsed++;
            }

            pos = r + 1;
        }
    }

    fin.close();

    cout << "PARSED (user,b,t) entries = " << parsed << endl;
    cout << "USERS LOADED = " << userBBTagInf.size() << endl;
}

/* ============================================================
 INFLUENCE COMPUTATION
 ============================================================ */

double computeBBInfluence(const vector<int> &slots)
{
    double totalInfluence = 0.0;

    for (auto &[user, bmap] : userBillboardInf)
    {
        double prod = 1.0;
        for (int b : slots)
        {
            auto it = bmap.find(b);
            if (it != bmap.end())
            {
                prod *= (1.0 - it->second);
            }
        }
        totalInfluence += (1.0 - prod);
    }
    return totalInfluence;
}
double computeTagInfluenceGivenSlots(
    const unordered_set<int> &Tprime,
    const unordered_set<int> &remainingSlots)
{
    double total = 0.0;

    for (const auto &[user, bbMap] : userBBTagInf)
    {
        double bestOverTags = 0.0;

        for (int t : Tprime)
        {
            double prod = 1.0;

            for (int b : remainingSlots)
            {
                auto itBB = bbMap.find(b);
                if (itBB == bbMap.end())
                    continue;

                auto itTag = itBB->second.find(t);
                if (itTag == itBB->second.end())
                    continue;

                prod *= (1.0 - itTag->second);
            }

            double p = 1.0 - prod;
            bestOverTags = max(bestOverTags, p);
        }

        total += bestOverTags;
    }

    return total;
}

// Compute influence of tag-set T'
// Marginal gain Δ(t | T')

double marginalGainGivenSlots(
    int t,
    const unordered_set<int> &Tprime,
    const unordered_set<int> &remainingSlots,
    double baseInfluence)
{
    unordered_set<int> temp = Tprime;
    temp.insert(t);

    return computeTagInfluenceGivenSlots(temp, remainingSlots) - baseInfluence;
}

void storeInf(int id)
{
    bbInf[id] = computeBBInfluence({id});
}

double getBillboardCost(int bb)
{
    uniform_real_distribution<double> dist1(0.9, 1.1);
    uniform_real_distribution<double> dist2(1.1, 1.5);

    double a = dist1(rng);
    double b = dist2(rng);
    return a * b * bbInf[bb];
}

void storeCost(int BB)
{
    bbCost[BB] = getBillboardCost(BB);
}

double computeTagInfluence(const unordered_set<int> &Tprime)
{
    double total = 0.0;

    for (auto &[user, tagMap] : userTagInf)
    {
        double best = 0.0;

        for (int t : Tprime)
        {
            auto it = tagMap.find(t);
            if (it != tagMap.end())
                best = max(best, it->second);
        }

        total += best;
    }

    return total;
}

double computeLinearTagInfluence(
    int tag,
    const vector<int> &slots)
{
    double total = 0.0;

    for (const auto &[user, bbMap] : userBBTagInf)
    {
        for (int b : slots)
        {
            auto itBB = bbMap.find(b);
            if (itBB == bbMap.end())
                continue;

            auto itTag = itBB->second.find(tag);
            if (itTag == itBB->second.end())
                continue;

            total += itTag->second;
        }
    }
    return total;
}

// Regret function
double regret(double achieved, double demand, double payment)
{
    if (achieved < demand)
    {
        return 0.5 * payment * (1.0 - achieved / demand);
    }
    else
    {
        return payment * (achieved - demand) / demand;
    }
}

double calculateInfAfterAllocation(const vector<pair<int, int>> &alloc)
{
    double totalInfluence = 0.0;

    for (const auto &userEntry : userBBTagInf)
    {
        const auto &bbMap = userEntry.second;
        double prod = 1.0;

        for (const auto &[tag, slot] : alloc)
        {
            auto itBB = bbMap.find(slot);
            if (itBB == bbMap.end())
                continue;

            auto itTag = itBB->second.find(tag);
            if (itTag == itBB->second.end())
                continue;

            prod *= (1.0 - itTag->second);
        }

        totalInfluence += (1.0 - prod);
    }

    return totalInfluence;
}

void accumulateRegret(
    double achieved,
    double demand,
    double payment)
{
    if (achieved < demand)
    {
        totalUnsatisfiedRegret +=
            payment * (1.0 - (0.5 * (achieved / demand)));
    }
    else
    {
        totalExcessiveRegret +=
            payment * (achieved - demand) / demand;
    }
}

double slotRegretGainForTag(
    int slot,
    int tag,
    const vector<pair<int, int>> &alloc,
    double currInfluence,
    double demand,
    double payment)
{
    vector<pair<int, int>> tempAlloc = alloc;
    tempAlloc.push_back({tag, slot});

    double newInfluence = calculateInfAfterAllocation(tempAlloc);

    double oldReg = regret(currInfluence, demand, payment);
    double newReg = regret(newInfluence, demand, payment);

    return oldReg - newReg;
}

double computeTotalRegret(
    const unordered_map<int, unordered_map<int, vector<int>>> &allocation,
    const vector<Advertiser> &advertisers)
{
    double unsat = 0.0, excess = 0.0;

    for (const Advertiser &adv : advertisers)
    {
        double achieved = 0.0;

        auto it = allocation.find(adv.id);
        if (it != allocation.end())
        {
            vector<pair<int, int>> alloc;
            for (const auto &[tag, slots] : it->second)
                for (int s : slots)
                    alloc.push_back({tag, s});

            achieved = calculateInfAfterAllocation(alloc);
        }

        if (achieved < adv.demand)
        {
            unsat += adv.payment *
                     (1.0 - (0.5 * achieved / adv.demand));
        }
        else
        {
            excess += adv.payment *
                      (achieved - adv.demand) / adv.demand;
        }
    }

    return unsat + excess;
}

unordered_set<int> getRemainingSlots(
    const unordered_map<int, unordered_map<int, vector<int>>> &allocation,
    const vector<BillboardSlot> &billboards)
{
    unordered_set<int> used;
    for (const auto &[_, tagMap] : allocation)
        for (const auto &[_, slots] : tagMap)
            for (int s : slots)
                used.insert(s);

    unordered_set<int> remaining;
    for (const auto &b : billboards)
        if (!used.count(b.b_id))
            remaining.insert(b.b_id);

    return remaining;
}

vector<Advertiser> getUnsatisfiedAdvertisers(
    const unordered_map<int, unordered_map<int, vector<int>>> &allocation,
    const vector<Advertiser> &advertisers)
{
    vector<Advertiser> unsatisfied;

    for (const Advertiser &adv : advertisers)
    {
        double achieved = 0.0;
        auto it = allocation.find(adv.id);

        if (it != allocation.end())
        {
            vector<pair<int, int>> alloc;
            for (const auto &[tag, slots] : it->second)
                for (int s : slots)
                    alloc.push_back({tag, s});

            achieved = calculateInfAfterAllocation(alloc);
        }

        if (achieved < adv.demand)
            unsatisfied.push_back(adv);
    }

    return unsatisfied;
}

/* ============================================================
 ALGORITHM 2: ADAPTIVE INFLUENTIAL TAG SELECTION
 ============================================================ */

vector<int> adaptiveTagSelection(
    const vector<int> &tagUniverse,
    const unordered_set<int> &remainingSlots)
{
    unordered_set<int> Tprime;
    vector<int> ans;

    double currInf =
        computeTagInfluenceGivenSlots(Tprime, remainingSlots);
    while (true)
    {
        int bestTag = -1;
        double bestGain = 0.0;

        for (int t : tagUniverse)
        {
            if (Tprime.count(t))
                continue;

            double gain = marginalGainGivenSlots(
                t,
                Tprime,
                remainingSlots,
                currInf);

            if (gain > bestGain)
            {
                bestGain = gain;
                bestTag = t;
            }
        }

        if (bestTag == -1 ||
            (bestGain <= 0.01 * currInf && !Tprime.empty()))
            break;

        Tprime.insert(bestTag);
        ans.push_back(bestTag);
        currInf += bestGain;
    }

    return ans;
}

unordered_map<int, unordered_map<int, vector<int>>>
budgetEffectiveGreedy(
    vector<Advertiser> &advertisers,
    vector<BillboardSlot> &billboards)
{
    // Sort advertisers by value density
    sort(advertisers.begin(), advertisers.end(),
         [](const Advertiser &a, const Advertiser &b)
         {
             return (a.payment / a.demand) > (b.payment / b.demand);
         });

    unordered_map<int, unordered_map<int, vector<int>>> allocation;

    unordered_set<int> availableSlots;
    for (auto &b : billboards)
        availableSlots.insert(b.b_id);

    for (Advertiser &adv : advertisers)
    {
        if (availableSlots.empty())
            break;

        /* 1️⃣ Slot-aware adaptive tag selection */
        vector<int> tagList =
            adaptiveTagSelection(adv.tagSet, availableSlots);
        if (tagList.empty())
            continue;

        vector<pair<int, int>> alloc;
        unordered_map<int, vector<int>> tagSlotMap;

        double currInfluence = calculateInfAfterAllocation(alloc);
        double spent = 0.0;

        int tagIndex = 0;
        int failCount = 0; // ⭐ NEW

        /* 2️⃣ Allocation loop (SAFE) */
        while (!availableSlots.empty() &&
               currInfluence < adv.demand &&
               spent < adv.payment)
        {
            int tag = tagList[tagIndex];

            int bestSlot = -1;
            double bestScore = -DBL_MAX;

            vector<int> candidateSlots(availableSlots.begin(), availableSlots.end());

            for (int s : candidateSlots)
            {
                double cost = bbCost[s];
                if (cost <= 0.0)
                    continue;

                double gain = slotRegretGainForTag(
                    s,
                    tag,
                    alloc,
                    currInfluence,
                    adv.demand,
                    adv.payment);

                if (gain <= 0.0)
                    continue;

                double score = gain / cost;

                if (score > bestScore)
                {
                    bestScore = score;
                    bestSlot = s;
                }
            }

            /* 🚨 No improving move exists */
            if (bestSlot == -1)
            {
                tagIndex = (tagIndex + 1) % tagList.size();
                failCount++;

                if (failCount >= (int)tagList.size())
                    break; // ✅ GUARANTEED EXIT

                continue;
            }

            /* 3️⃣ Commit allocation */
            failCount = 0;

            alloc.push_back({tag, bestSlot});
            tagSlotMap[tag].push_back(bestSlot);

            availableSlots.erase(bestSlot);
            spent += bbCost[bestSlot];

            currInfluence =
                calculateInfAfterAllocation(alloc);

            tagIndex = (tagIndex + 1) % tagList.size();
        }

        allocation[adv.id] = tagSlotMap;

        double achievedInfluence =
            calculateInfAfterAllocation(alloc);

        /* Satisfaction */
        double satisfaction =
            (achievedInfluence / adv.demand) * 100.0;

        /* Advertiser summary */
        cout << "Advertiser " << adv.id << " Stats:\n";
        cout << " Demand = " << adv.demand << "\n";
        cout << " Achieved Influence = " << achievedInfluence << "\n";
        cout << " Satisfaction (%) = " << satisfaction << "\n";
        cout << " Budget Spent = " << spent << "\n";
    }

    return allocation;
}

unordered_map<int, unordered_map<int, vector<int>>>
randomRoundRobinAllocation(
    vector<Advertiser> &advertisers,
    vector<BillboardSlot> &billboards)
{
    unordered_map<int, unordered_map<int, vector<int>>> allocation;

    unordered_set<int> availableSlots;
    for (auto &b : billboards)
        availableSlots.insert(b.b_id);

    for (Advertiser &adv : advertisers)
    {
        if (availableSlots.empty())
            break;

        /* 1️⃣ Adaptive tag selection (UNCHANGED) */
        vector<int> tagList =
            adaptiveTagSelection(adv.tagSet, availableSlots);

        if (tagList.empty())
            continue;

        vector<pair<int, int>> alloc;
        unordered_map<int, vector<int>> tagSlotMap;

        double currInfluence = calculateInfAfterAllocation(alloc);
        double spent = 0.0;

        int tagIndex = 0;
        int failCount = 0;

        /* 2️⃣ RANDOM ROUND-ROBIN ALLOCATION (SAFE) */
        while (!availableSlots.empty() &&
               currInfluence < adv.demand &&
               spent < adv.payment)
        {
            int tag = tagList[tagIndex];

            if (availableSlots.empty())
                break;

            /* Pick random slot from ALL remainingSlots */
            auto it = availableSlots.begin();
            advance(it, rng() % availableSlots.size());
            int slot = *it;

            double cost = bbCost[slot];

            /* 🚨 If budget exceeded, skip tag */
            if (spent + cost > adv.payment)
            {
                tagIndex = (tagIndex + 1) % tagList.size();
                failCount++;

                if (failCount >= (int)tagList.size())
                    break; // ✅ guaranteed termination

                continue;
            }

            /* 3️⃣ Commit allocation */
            failCount = 0;

            alloc.push_back({tag, slot});
            tagSlotMap[tag].push_back(slot);

            availableSlots.erase(slot);
            spent += cost;

            currInfluence =
                calculateInfAfterAllocation(alloc);

            tagIndex = (tagIndex + 1) % tagList.size();
        }

        allocation[adv.id] = tagSlotMap;

        /* 4️⃣ Advertiser statistics (SAME AS GREEDY) */
        double achievedInfluence =
            calculateInfAfterAllocation(alloc);

        double satisfaction =
            (achievedInfluence / adv.demand) * 100.0;

        cout << "Advertiser " << adv.id << " Stats:\n";
        cout << " Demand = " << adv.demand << "\n";
        cout << " Achieved Influence = " << achievedInfluence << "\n";
        cout << " Satisfaction (%) = " << satisfaction << "\n";
        cout << " Budget Spent = " << spent << "\n";
    }

    return allocation;
}

unordered_map<int, unordered_map<int, vector<int>>>
salvageGreedyNoTagSelection(
    vector<Advertiser> &advertisers,
    unordered_set<int> &availableSlots,
    unordered_map<int, unordered_map<int, vector<int>>> &baseAllocation)
{
    unordered_map<int, unordered_map<int, vector<int>>> allocation;

    for (Advertiser &adv : advertisers)
    {
        if (availableSlots.empty())
            break;

        /* 🚨 Use ALL tags (no selection) */
        vector<int> tagList = adv.tagSet;
        if (tagList.empty())
            continue;

        /* 🔁 Initialize with existing allocation */
        vector<pair<int, int>> alloc;

        auto itBase = baseAllocation.find(adv.id);
        if (itBase != baseAllocation.end())
        {
            for (const auto &[tag, slots] : itBase->second)
                for (int s : slots)
                    alloc.push_back({tag, s});
        }

        double currInfluence =
            calculateInfAfterAllocation(alloc);

        double spent = 0.0;
        int tagIndex = 0;
        int failCount = 0;

        /* 🧠 Salvage greedy loop */
        while (!availableSlots.empty() &&
               currInfluence < adv.demand &&
               spent < adv.payment)
        {
            int tag = tagList[tagIndex];

            int bestSlot = -1;
            double bestScore = -DBL_MAX;

            for (int s : availableSlots)
            {
                double cost = bbCost[s];
                if (cost <= 0.0 || spent + cost > adv.payment)
                    continue;

                double gain = slotRegretGainForTag(
                    s,
                    tag,
                    alloc,
                    currInfluence,
                    adv.demand,
                    adv.payment);

                if (gain <= 0.0)
                    continue;

                double score = gain / cost;
                if (score > bestScore)
                {
                    bestScore = score;
                    bestSlot = s;
                }
            }

            /* 🚨 No improving move for this tag */
            if (bestSlot == -1)
            {
                tagIndex = (tagIndex + 1) % tagList.size();
                failCount++;

                if (failCount >= (int)tagList.size())
                    break;

                continue;
            }

            /* ✅ Commit salvage allocation */
            failCount = 0;

            alloc.push_back({tag, bestSlot});
            allocation[adv.id][tag].push_back(bestSlot);

            availableSlots.erase(bestSlot);
            spent += bbCost[bestSlot];

            currInfluence =
                calculateInfAfterAllocation(alloc);

            tagIndex = (tagIndex + 1) % tagList.size();
        }
    }

    return allocation;
}

/* ============================================================
 MAIN
 ============================================================ */

int main()
{
    auto start = chrono::high_resolution_clock::now();

    /* ===================== LOAD DATA ===================== */

    vector<Advertiser> advertisers = loadAdvertisers("advertisers1.csv");
    cout << advertisers.size() << endl;

    vector<BillboardSlot> billboards = loadBillboards("BB.csv");
    cout << billboards.size() << endl;

    loadUserBillboardInf("UB_Map.csv");
    loadUserTagInfluence("UT_Map.csv");
    cout << userBillboardInf.size() << endl;

    loadUserBillboardTagInf("UserSlotTagInfluence.csv");
    cout << userBBTagInf.size() << endl;

    /* ===================== PRECOMPUTE ===================== */

    for (const auto &b : billboards)
    {
        storeInf(b.b_id);
        storeCost(b.b_id);
    }

    /* ===================== PHASE 1 ===================== */
    cout << "\nRunning Budget-Effective Greedy...\n";

    auto advertisersForGreedy = advertisers;

    auto allocGreedy =
        budgetEffectiveGreedy(advertisersForGreedy, billboards);

    double regretGreedy =
        computeTotalRegret(allocGreedy, advertisers);

    cout << "Greedy Total Regret = "
         << regretGreedy << "\n";

    /* ===================== PHASE 2 ===================== */
    cout << "\nRunning Random Round-Robin...\n";
    auto advertisersForRandom = advertisers;
    auto allocRandom =
        randomRoundRobinAllocation(advertisersForRandom, billboards);

    double regretRandom =
        computeTotalRegret(allocRandom, advertisers);

    cout << "Random Total Regret = "
         << regretRandom << "\n";

    /* ===================== SELECT BEST ===================== */

    unordered_map<int, unordered_map<int, vector<int>>> bestAllocation;

    if (regretGreedy <= regretRandom)
    {
        cout << "\nChoosing GREEDY allocation\n";
        bestAllocation = allocGreedy;
    }
    else
    {
        cout << "\nChoosing RANDOM allocation\n";
        bestAllocation = allocRandom;
    }

    /* ===================== PHASE 3: SALVAGE ===================== */

    cout << "\nRunning salvage greedy (no tag selection)...\n";

    // Remaining slots
    unordered_set<int> usedSlots;
    for (const auto &[_, tagMap] : bestAllocation)
        for (const auto &[_, slots] : tagMap)
            for (int s : slots)
                usedSlots.insert(s);

    unordered_set<int> remainingSlots;
    for (const auto &b : billboards)
        if (!usedSlots.count(b.b_id))
            remainingSlots.insert(b.b_id);

    // Unsatisfied advertisers
    vector<Advertiser> unsatisfied;
    for (const Advertiser &adv : advertisers)
    {
        double achieved = 0.0;
        auto it = bestAllocation.find(adv.id);

        if (it != bestAllocation.end())
        {
            vector<pair<int, int>> alloc;
            for (const auto &[tag, slots] : it->second)
                for (int s : slots)
                    alloc.push_back({tag, s});

            achieved = calculateInfAfterAllocation(alloc);
        }

        if (achieved < adv.demand)
            unsatisfied.push_back(adv);
    }

    if (!remainingSlots.empty() && !unsatisfied.empty())
    {
        auto salvageAlloc =
            salvageGreedyNoTagSelection(
                unsatisfied,
                remainingSlots,
                bestAllocation);

        // Merge salvage allocation
        for (auto &[advId, tagMap] : salvageAlloc)
            for (auto &[tag, slots] : tagMap)
                for (int s : slots)
                    bestAllocation[advId][tag].push_back(s);
    }

    /* ===================== FINAL REGRET ===================== */

    totalUnsatisfiedRegret = 0.0;
    totalExcessiveRegret = 0.0;
    fullySatisfiedAdvertisers = 0;

    for (const Advertiser &adv : advertisers)
    {
        double achieved = 0.0;
        auto it = bestAllocation.find(adv.id);

        if (it != bestAllocation.end())
        {
            vector<pair<int, int>> alloc;
            for (const auto &[tag, slots] : it->second)
                for (int s : slots)
                    alloc.push_back({tag, s});

            achieved = calculateInfAfterAllocation(alloc);
        }

        accumulateRegret(
            achieved, adv.demand, adv.payment);

        if (achieved >= adv.demand)
            fullySatisfiedAdvertisers++;
    }

    /* ===================== OUTPUT ===================== */

    cout << "\n========== FINAL ALLOCATION ==========\n";
    for (const auto &[advId, tagMap] : bestAllocation)
    {
        cout << "Advertiser " << advId << ":\n";
        for (const auto &[tag, slots] : tagMap)
        {
            cout << " Tag " << tag << " -> Slots: ";
            for (int s : slots)
                cout << s << " ";
            cout << "\n";

            cout << " Influence of Tag: "
                 << computeLinearTagInfluence(tag, slots)
                 << "\n";
        }
        cout << endl;
    }

    cout << "\n========== FINAL REGRET SUMMARY ==========\n";
    cout << "Total Unsatisfied Regret = "
         << totalUnsatisfiedRegret << "\n";
    cout << "Total Excessive Regret = "
         << totalExcessiveRegret << "\n";
    cout << "Total Regret = "
         << (totalUnsatisfiedRegret + totalExcessiveRegret)
         << "\n";

    cout << "\nAdvertisers Fully Satisfied = "
         << fullySatisfiedAdvertisers
         << " / " << advertisers.size() << "\n";

    auto end = chrono::high_resolution_clock::now();
    cout << "\nExecution time: "
         << chrono::duration<double>(end - start).count()
         << " seconds\n";
}

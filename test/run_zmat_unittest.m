function [nfail, npass] = run_zmat_unittest(groups, verbose)
%
% run_zmat_unittest
%    or
% [nfail, npass] = run_zmat_unittest(groups, verbose)
%
% A thorough unit test of zmat: every compression method on every input class and shape, byte
% exact in both directions, plus levels, threading, block indices, byte shuffle, base64 line
% modes, the info struct, corrupt and truncated streams, interoperability with the command-line
% tools, special matrix types, labelac, and large inputs across block boundaries.
%
% input:
%      groups: (optional) a cell array of group names (default: all), among
%         'api'       defaults, the info struct, argument checks and error messages
%         'roundtrip' every method x every class x shapes and contents, both directions
%         'levels'    every valid level of every method; the documented defaults
%         'threads'   nthread: zlib/gzip blocks (same bytes for any thread count), info.offsets,
%                     a wrong block index, the other threaded codecs
%         'shuffle'   the byte shuffle (wrapper-level and blosc2's), typesize
%         'base64'    RFC 4648 vectors, the three newline modes, all byte values
%         'corrupt'   truncated, altered, junk and empty streams: no crash, and no silent wrong
%                     data from the formats that carry a checksum
%         'interop'   streams read by, and read from, gzip, xz, lzip, zstd, base64 and Python's
%                     zlib, when they are installed
%         'special'   sparse matrices; Octave diagonal, permutation and range types
%         'labelac'   the label-array codecs (labelac, slabelac): classes, shapes, typesize/dims, errors
%         'large'     inputs across the zlib block boundaries, and 64 MB inputs
%      verbose: (optional) 1 to print every passing check (default 0: failures and a summary)
%
% output:
%      nfail: the number of failed checks; without outputs, an error is raised when it is not 0
%      npass: the number of passed checks
%
% Checks that fail because of a known limitation are reported as KNOWN and do not count as
% failures; one that passes is reported as FIXED, so it can be moved to the ordinary checks.
%
% license:
%     BSD or GPL version 3, see LICENSE_{BSD,GPLv3}.txt files for details
%
% -- this function is part of ZMat toolbox (https://github.com/NeuroJSON/zmat)
%

all_groups = {'api', 'roundtrip', 'levels', 'threads', 'shuffle', 'base64', 'corrupt', ...
              'interop', 'special', 'labelac', 'large'};
if (nargin < 1 || isempty(groups))
    groups = all_groups;
end
if (ischar(groups))
    groups = {groups};
end
if (nargin < 2)
    verbose = 0;
end

tally('reset', verbose);
ws = warning('off', 'all');            % zmat warns on every failed decode: the checks look at status
restore = onCleanup(@() warning(ws));
t0 = tic;
av = methods_available();
fprintf('zmat unit test (%s), methods: %s\n', engine(), sprintf('%s ', av{:}));

for i = 1:numel(groups)
    g = groups{i};
    if (~any(strcmp(g, all_groups)))
        error('run_zmat_unittest: unknown group "%s"', g);
    end
    fprintf('%s\n== %s\n', char(61 * ones(1, 79)), g);
    before = tally('get');
    try
        feval(['group_' g]);
    catch err
        check([g ': the group ran to its end'], false, err.message);
    end
    after = tally('get');
    fprintf('   %d passed, %d failed, %d known, %d skipped\n', after(1) - before(1), ...
            after(2) - before(2), after(3) - before(3), after(4) - before(4));
end

c = tally('get');
fprintf('%s\nzmat unit test: %d passed, %d failed, %d known, %d skipped (%.1f s)\n', ...
        char(61 * ones(1, 79)), c(1), c(2), c(3), c(4), toc(t0));
nfail = c(2);
npass = c(1);
if (nargout == 0 && nfail > 0)
    error('run_zmat_unittest: %d checks failed', nfail);
end
end

%% =========================================================================
%% groups
%% =========================================================================

function group_api()
x = uint8(mod((0:999) * 7, 251));
check('zmat(x) is zlib at the default level', isequal(zmat(x), zmat(x, 1, 'zlib')));
check('zmat(z, 0) decodes zlib', isequal(zmat(zmat(x), 0), x));
[z, info] = zmat(x, 1, 'gzip');
check('zmat(z, info) takes the method from info', same(zmat(z, info), x));
check('info.method', strcmp(info.method, 'gzip'));
check('info.level is the iscompress flag', isequal(info.level, 1));
check('info.status after compression is not negative', info.status >= 0);
[~, info] = zmat(reshape(int16(1:24), 2, 3, 4), -3, 'zlib');
check('info.type', strcmp(info.type, 'int16'));
check('info.size keeps an N-D shape', isequal(info.size, [2 3 4]));
check('info.byte', isequal(info.byte, 2));
check('info.level of a negative level', isequal(info.level, -3));
[~, info] = zmat(true(3, 4), 1, 'lz4');
check('info of a logical array', strcmp(info.type, 'logical') && isequal(info.byte, 1));
[~, info] = zmat(single(1:5), 1, 'zstd');
check('info.offsets is empty for a codec without blocks', isempty(info.offsets));

% outputs are uint8 rows
for m = methods_available()
    z = zmat(reshape(uint8(1:60), 3, 4, 5), 1, m{1});
    check(['compressed ' m{1} ' is a uint8 row'], isa(z, 'uint8') && size(z, 1) == 1 && ndims(z) == 2);
    d = zmat(z, 0, m{1});
    check(['decompressed ' m{1} ' (no info) is a uint8 row'], isa(d, 'uint8') && size(d, 1) == 1);
end

% the same bytes whether or not info is asked for, and from one call to the next
for m = methods_available()
    y = uint16(mod((1:3000) * 13, 1000));
    z1 = zmat(y, 1, m{1});
    [z2, ~] = zmat(y, 1, m{1});
    check(['deterministic ' m{1}], isequal(z1, z2) && isequal(z1, zmat(y, 1, m{1})));
end

% options: unknown names are ignored, values may be any numeric class
check('an unknown option is ignored', isequal(zmat(x, 1, 'zlib', 'nosuchoption', 3), zmat(x, 1, 'zlib')));
check('nthread as an integer class', isequal(zmat(x, 1, 'zlib', 'nthread', int32(4)), zmat(x, 1, 'zlib', 'nthread', 4)));

% argument errors
expect_error('empty method', @() zmat(x, 1, ''), 'non-empty');
expect_error('unsupported method', @() zmat(x, 1, 'nosuchmethod'), 'not supported');
expect_error('cell input', @() zmat({1, 2}), 'input must be');
expect_error('struct input', @() zmat(struct('a', 1)), 'input must be');
expect_error('function handle input', @() zmat(@sin), 'input must be');
expect_error('complex input', @() zmat([1 + 2i, 3]), 'input must be');
expect_error('complex sparse input', @() zmat(sparse([1 + 2i, 0, 3])), 'input must be');
if (exist('string', 'builtin') || exist('string', 'file'))
    try
        s = string('abc');
        if (~ischar(s))
            expect_error('string input', @() zmat(s), 'input must be');
        end
    catch
    end
end

% char: ASCII text keeps its bytes
t = 'The quick brown fox jumps over the lazy dog 0123456789';
[z, info] = zmat(t, 1, 'zlib');
check('char input: its bytes', isequal(zmat(z, 0, 'zlib'), uint8(t)));
r = zmat(z, info);
known('char input comes back as char through info', ischar(r) && isequal(r, t), ...
      'info.type is ''uint8'': zmat(z, info) returns uint8, not char');
check('char input comes back with its values', isequal(double(r), double(t)));
w = char([72 300 500]);
known('characters above 255 survive', isequal(double(zmat(zmat(w), 0)), [72 300 500]), ...
      'char is converted with uint8(): code points above 255 become 255 (MATLAB) or 0 (Octave)');
end

%% -------------------------------------------------------------------------
function group_roundtrip()
D = datasets();
for m = methods_available()
    meth = m{1};
    nok = 0;
    for k = 1:numel(D)
        x = D{k}{2};
        name = [meth ': ' D{k}{1}];
        if (any(strcmp(meth, {'labelac', 'slabelac'})) && isempty(x))
            continue                        % (labelac: below, in its own group)
        end
        try
            [z, info] = zmat(x, 1, meth);
        catch err
            check([name ': compresses'], false, err.message);
            continue
        end
        if (isempty(x))
            ok = isempty(z) || isa(z, 'uint8');
        else
            ok = isa(z, 'uint8') && size(z, 1) == 1;
        end
        ok = ok & isequal(zmat(x, 1, meth), z);
        raw = zmat(z, 0, meth);
        ok = ok & isequal(reshape(uint8(raw), 1, []), bytes_of(x));
        r = zmat(z, info);
        want = x;
        if (ischar(x))
            want = uint8(x);                % (char comes back as uint8: see the api group)
        end
        ok = ok & same(r, want);
        ok = ok & isequal(info.size, size(x)) & strcmp(info.method, meth);
        if (ok)
            nok = nok + 1;
        else
            check(name, false, sprintf('raw bytes %d, restored %s %s', ...
                                       isequal(reshape(uint8(raw), 1, []), bytes_of(x)), class(r), mat2str(size(r))));
        end
    end
    check(sprintf('%s: %d inputs round trip exactly (bytes, class, shape)', meth, nok), true);
end
end

%% -------------------------------------------------------------------------
function group_levels()
txt = uint8(repmat('levels: the quick brown fox jumps over the lazy dog; 0123456789 ', 1, 400));
txt = [txt, uint8(mod((0:20000).^2, 97))];
ranges = {'zlib', 1:9; 'gzip', 1:9; 'lzma', 1:9; 'lzip', 1:9; 'xz', 1:9; 'lz4', 1; ...
          'lz4hc', 1:16; 'zstd', 1:19; 'blosc2blosclz', 1:9; 'blosc2lz4', 1:9; 'blosc2lz4hc', 1:9; ...
          'blosc2zlib', 1:9; 'blosc2zstd', 1:9};
av = methods_available();
for i = 1:size(ranges, 1)
    meth = ranges{i, 1};
    if (~any(strcmp(meth, av)))
        skip([meth ' levels'], 'not in this build');
        continue
    end
    lv = ranges{i, 2};
    sz = zeros(size(lv));
    ok = true;
    for j = 1:numel(lv)
        z = zmat(txt, -lv(j), meth);
        sz(j) = numel(z);
        ok = ok && isequal(zmat(z, 0, meth), txt);
    end
    check(sprintf('%s: levels %d-%d round trip', meth, lv(1), lv(end)), ok);
    if (numel(lv) > 1)
        check(sprintf('%s: the highest level is not larger than the lowest (%d vs %d bytes)', ...
                      meth, sz(end), sz(1)), sz(end) <= sz(1));
    end
end
% the documented defaults (iscompress = 1)
defaults = {'zlib', 6; 'gzip', 6; 'lzma', 5; 'lzip', 5; 'lz4hc', 8};
for i = 1:size(defaults, 1)
    if (any(strcmp(defaults{i, 1}, av)))
        check(sprintf('%s: iscompress=1 is level %d', defaults{i, :}), ...
              isequal(zmat(txt, 1, defaults{i, 1}), zmat(txt, -defaults{i, 2}, defaults{i, 1})));
    end
end
check('zlib: a level beyond -9 is -9', isequal(zmat(txt, -15, 'zlib'), zmat(txt, -9, 'zlib')));
check('zlib: a fractional level is rounded', isequal(zmat(txt, -2.6, 'zlib'), zmat(txt, -3, 'zlib')));
check('gzip: a level beyond -9 is -9', isequal(zmat(txt, -12, 'gzip'), zmat(txt, -9, 'gzip')));
end

%% -------------------------------------------------------------------------
function group_threads()
rand('state', 11);
y = uint8(floor(rand(1, 7e6).^4 * 256));        % compressible, several zlib blocks
for meth = {'zlib', 'gzip'}
    m = meth{1};
    z = {};
    for nt = [1 2 8 32]
        z{end + 1} = zmat(y, 1, m, 'nthread', nt);
    end
    check([m ': the same bytes for 1, 2, 8 and 32 threads'], isequal(z{1}, z{2}, z{3}, z{4}));
    zs = zmat(y, 1, m, 'nthread', -1);
    check([m ': nthread < 0 gives the single-stream output'], ~isequal(zs, z{3}) && isequal(zmat(zs, 0, m), y));
    check([m ': the single stream is not larger'], numel(zs) <= numel(z{3}));
    [zb, info] = zmat(y, 1, m);
    o = info.offsets;
    check([m ': info.offsets is 2 x (blocks + 1)'], size(o, 1) == 2 && size(o, 2) >= 3);
    check([m ': offsets start at the data and end at its length'], o(2, 1) == 0 && o(2, end) == numel(y) && o(1, end) <= numel(zb));
    check([m ': offsets increase'], all(diff(o(1, :)) > 0) && all(diff(o(2, :)) > 0));
    check([m ': decoded with the block index'], isequal(zmat(zb, info), y));
    check([m ': decoded without it'], isequal(zmat(zb, 0, m), y));
    check([m ': the ''offsets'' option'], isequal(zmat(zb, 0, m, 'offsets', o), y));
    bad = info;
    bad.offsets(1, 2) = bad.offsets(1, 2) + 5;
    check([m ': a wrong block index falls back to a serial inflate'], isequal(zmat(zb, bad), y));
    bad.offsets = o(:, 1:end - 1);
    check([m ': a short block index falls back too'], isequal(zmat(zb, bad), y));
    check([m ': one-thread decoding'], isequal(zmat(zb, 0, m, 'nthread', 1), y));
end
% the other threaded codecs: any thread count compresses, and decodes any other's output
for meth = {'lzip', 'lzma', 'xz', 'zstd', 'blosc2lz4', 'blosc2zstd', 'blosc2zlib'}
    m = meth{1};
    if (~any(strcmp(m, methods_available())))
        skip([m ' threads'], 'not in this build');
        continue
    end
    yy = y(1:3e6);
    ok = true;
    zz = {};
    for nt = [1 4 16]
        zz{end + 1} = zmat(yy, 1, m, 'nthread', nt);
        ok = ok && isequal(zmat(zz{end}, 0, m, 'nthread', 1), yy) && isequal(zmat(zz{end}, 0, m, 'nthread', 8), yy);
    end
    check([m ': 1, 4 and 16 threads, decoded with 1 and 8'], ok);
end
end

%% -------------------------------------------------------------------------
function group_shuffle()
v = {uint16(mod((1:5000) * 37, 4000)), int32((1:4000) * 65537 - 1e6), single(sin((1:3000) / 50)), ...
     (1:2000)' * pi, uint64(1:1500) * 2^35};
av = methods_available();
for meth = {'zlib', 'gzip', 'lzma', 'lzip', 'xz', 'lz4', 'lz4hc', 'zstd'}
    m = meth{1};
    if (~any(strcmp(m, av)))
        continue
    end
    ok = true;
    okraw = true;
    okplain = true;
    for k = 1:numel(v)
        x = v{k};
        es = numel(bytes_of(x(1)));
        [z, info] = zmat(x, 1, m, 'shuffle', 1);
        ok = ok && same(zmat(z, info), x) && isequal(info.shuffle, 1) && isequal(info.typesize, es);
        b = reshape(bytes_of(x), es, []);
        okraw = okraw && isequal(zmat(z, 0, m), reshape(b', 1, []));     % the shuffled bytes
        okplain = okplain && isequal(zmat(x, 1, m, 'shuffle', 1), zmat(x, 1, m));
    end
    check([m ': shuffled with info, restored'], ok);
    check([m ': the stream holds the shuffled bytes'], okraw);
    check([m ': without info output, shuffle is not applied'], okplain);
    [z, info] = zmat(v{2}, 1, m, 'shuffle', 1, 'typesize', 2);
    check([m ': shuffle with a typesize other than the element size'], same(zmat(z, info), v{2}));
end
for meth = {'blosc2blosclz', 'blosc2lz4', 'blosc2lz4hc', 'blosc2zlib', 'blosc2zstd'}
    m = meth{1};
    if (~any(strcmp(m, av)))
        continue
    end
    ok = true;
    for k = 1:numel(v)
        for sh = [0 1]
            for ts = [1 2 4 8]
                [z, info] = zmat(v{k}, 1, m, 'shuffle', sh, 'typesize', ts);
                ok = ok && same(zmat(z, info), v{k}) && isequal(zmat(z, 0, m), bytes_of(v{k}));
            end
        end
    end
    check([m ': shuffle 0/1 x typesize 1, 2, 4, 8'], ok);
end
end

%% -------------------------------------------------------------------------
function group_base64()
rfc = {'', ''; 'f', 'Zg=='; 'fo', 'Zm8='; 'foo', 'Zm9v'; 'foob', 'Zm9vYg=='; 'fooba', 'Zm9vYmE='; 'foobar', 'Zm9vYmFy'};
for i = 2:size(rfc, 1)
    e = char(zmat(rfc{i, 1}, 1, 'base64'));
    check(sprintf('RFC 4648: "%s"', rfc{i, 1}), strcmp(e, rfc{i, 2}));
    check(sprintf('RFC 4648 decode: "%s"', rfc{i, 2}), isequal(char(zmat(rfc{i, 2}, 0, 'base64')), rfc{i, 1}));
end
x = uint8(0:255);
x = [x, x(end:-1:1), x];
e1 = zmat(x, 1, 'base64');
e2 = zmat(x, 2, 'base64');
e3 = zmat(x, 3, 'base64');
check('level 1: a uint8 row without newlines', isa(e1, 'uint8') && ~any(e1 == 10));
check('level 2: char, no trailing newline', ischar(e2) && e2(end) ~= 10 && any(e2 == 10));
check('level 3: char, ending with a newline', ischar(e3) && e3(end) == 10);
lns = regexp(e3, '\n', 'split');
lns = lns(1:end - 1);
check('lines are 72 characters (the last may be shorter)', all(cellfun('length', lns(1:end - 1)) == 72) && length(lns{end}) <= 72);
check('levels 2 and 3 are level 1 with newlines', isequal(e2(e2 ~= 10), char(e1)) && isequal(e3(e3 ~= 10), char(e1)));
check('all byte values, level 1', isequal(zmat(e1, 0, 'base64'), x));
check('all byte values, from level 2 text', isequal(zmat(e2, 0, 'base64'), x));
check('all byte values, from level 3 text', isequal(zmat(e3, 0, 'base64'), x));
for n = 1:7
    y = uint8(mod((1:n) * 41, 256));
    check(sprintf('length %d (padding)', n), isequal(zmat(zmat(y, 1, 'base64'), 0, 'base64'), y));
end
[z, info] = zmat(reshape(single(1:12), 3, 4), 1, 'base64');
check('typed arrays through info', same(zmat(z, info), reshape(single(1:12), 3, 4)));
end

%% -------------------------------------------------------------------------
function group_corrupt()
rand('state', 5);
y = uint8(floor(rand(1, 200000).^3 * 256));
checksummed = {'zlib', 'gzip', 'lzip', 'xz'};     % (the formats that carry a checksum)
for m = methods_available()
    meth = m{1};
    if (any(strcmp(meth, {'labelac', 'slabelac'})))
        d = uint8(mod(floor((0:39999) / 97), 5));
    else
        d = y;
    end
    z = zmat(d, 1, meth);
    if (strcmp(meth, 'base64'))
        z = zmat(d, 1, 'base64');
    end
    cases = {'truncated', z(1:floor(end / 2)); 'one byte left', z(1); 'last byte dropped', z(1:end - 1); ...
             'a byte altered', altered(z); 'junk', uint8(mod((1:300) * 151, 256)); 'empty', uint8([])};
    for c = 1:size(cases, 1)
        name = sprintf('%s, %s', meth, cases{c, 1});
        try
            [r, info] = zmat(cases{c, 2}, 0, meth);
            st = info.status;
        catch err
            check([name ': an error, not a crash'], true);
            continue
        end
        if (isequal(r, d))
            check([name ': no crash (and the data happened to survive)'], true);
            continue
        end
        silent = (st >= 0) && ~isempty(r);
        isck = any(strcmp(meth, checksummed));
        if (isck && strcmp(meth, 'lzip') && silent && any(strcmp(cases{c, 1}, {'truncated', 'last byte dropped'})))
            known([name ': detected'], false, 'a truncated multi-member lzip stream returns its complete members, status 0');
        elseif (isck && ~strcmp(cases{c, 1}, 'empty'))
            check([name ': detected (status < 0 or no output)'], ~silent, sprintf('status %d, %d bytes', st, numel(r)));
        else
            check([name ': no crash'], true);
        end
    end
end
end

%% -------------------------------------------------------------------------
function group_interop()
rand('state', 3);
y = uint8([repmat('interop test line, ', 1, 2000), char(floor(rand(1, 50000).^2 * 256))]);
tmp = tempname();
fin = [tmp '.in'];
fout = [tmp '.out'];
cleanup = onCleanup(@() delete_files({fin, fout, [fout '.err']}));
tools = {'gzip', 'gzip', 'gzip -dc', 'gzip -c'; ...
         'xz', 'xz', 'xz -dc', 'xz -c'; ...
         'lzma', 'xz', 'xz --format=lzma -dc', 'xz --format=lzma -c'; ...
         'lzip', 'lzip', 'lzip -dc', 'lzip -c'; ...
         'zstd', 'zstd', 'zstd -q -dc', 'zstd -q -c'; ...
         'base64', 'base64', 'base64 -d', 'base64'};
av = methods_available();
for i = 1:size(tools, 1)
    meth = tools{i, 1};
    if (~any(strcmp(meth, av)))
        skip([meth ' interop'], 'not in this build');
        continue
    end
    if (~has_tool(tools{i, 2}))
        skip([meth ' interop'], [tools{i, 2} ' is not installed']);
        continue
    end
    % zmat -> the tool
    write_bytes(fin, zmat(y, 1, meth));
    st = shell(sprintf('%s < "%s" > "%s" 2> "%s.err"', tools{i, 3}, fin, fout, fout));
    ok = (st == 0) && isequal(read_bytes(fout), y);
    if (strcmp(meth, 'lzma'))
        known(sprintf('%s: the %s tool reads zmat''s stream', meth, tools{i, 2}), ok, ...
              'zmat''s lzma stream has a standard .lzma header, but xz and Python''s lzma call its data corrupt');
    else
        check(sprintf('%s: the %s tool reads zmat''s stream', meth, tools{i, 2}), ok);
    end
    % the tool -> zmat
    write_bytes(fin, y);
    st = shell(sprintf('%s < "%s" > "%s" 2> "%s.err"', tools{i, 4}, fin, fout, fout));
    if (st ~= 0)
        check(sprintf('%s: the %s tool compresses', meth, tools{i, 2}), false);
        continue
    end
    z = read_bytes(fout);
    try
        r = zmat(z, 0, meth);
        ok = isequal(r, y);
    catch
        ok = false;
    end
    if (strcmp(meth, 'xz'))
        known(sprintf('%s: zmat reads the %s tool''s stream', meth, tools{i, 2}), ok, ...
              'zmat''s xz decoder rejects .xz files from xz (status 17), whatever their check type');
    else
        check(sprintf('%s: zmat reads the %s tool''s stream', meth, tools{i, 2}), ok);
    end
end
% zlib: Python's zlib module, both ways
py = '';
for p = {'python3', 'python'}
    if (has_tool(p{1}))
        py = p{1};
        break
    end
end
if (isempty(py))
    skip('zlib interop', 'Python is not installed');
else
    write_bytes(fin, zmat(y, 1, 'zlib'));
    st = shell(sprintf('%s -c "import zlib,sys; d=zlib.decompress(open(sys.argv[1],''rb'').read()); open(sys.argv[2],''wb'').write(d)" "%s" "%s"', py, fin, fout));
    check('zlib: Python reads zmat''s (blocked) stream', st == 0 && isequal(read_bytes(fout), y));
    write_bytes(fin, zmat(y, 1, 'zlib', 'nthread', -1));
    st = shell(sprintf('%s -c "import zlib,sys; d=zlib.decompress(open(sys.argv[1],''rb'').read()); open(sys.argv[2],''wb'').write(d)" "%s" "%s"', py, fin, fout));
    check('zlib: Python reads zmat''s single stream', st == 0 && isequal(read_bytes(fout), y));
    write_bytes(fin, y);
    st = shell(sprintf('%s -c "import zlib,sys; open(sys.argv[2],''wb'').write(zlib.compress(open(sys.argv[1],''rb'').read(), 9))" "%s" "%s"', py, fin, fout));
    check('zlib: zmat reads Python''s stream', st == 0 && isequal(zmat(read_bytes(fout), 0, 'zlib'), y));
end
end

%% -------------------------------------------------------------------------
function group_special()
isoctave = exist('OCTAVE_VERSION', 'builtin') ~= 0;
rand('state', 2);
S = {'sparse eye(100)', sparse(eye(100)); 'sparse random', sprand(120, 80, 0.05); ...
     'sparse column', sparse([3; 0; 0; 7; 0; 0; 11]); 'sparse row', sparse([0 0 5 0 -1]); ...
     'sparse all zeros', sparse(40, 30); 'sparse 0x0', sparse(0, 0); 'sparse with -0, Inf, NaN', sparse([1 2 3], [1 2 3], [-0.5 Inf NaN])};
for m = {'zlib', 'gzip', 'lz4', 'lzma', 'zstd', 'blosc2zstd'}
    if (~any(strcmp(m{1}, methods_available())))
        continue
    end
    ok = true;
    for k = 1:size(S, 1)
        [z, info] = zmat(S{k, 2}, 1, m{1});
        r = zmat(z, info);
        ok = ok && issparse(r) && isequal(size(r), size(S{k, 2})) && isequaln_(full(r), full(S{k, 2}));
    end
    check(sprintf('%d sparse matrices via %s', size(S, 1), m{1}), ok);
end
[~, info] = zmat(sparse(eye(10)));
check('sparse info fields', strcmp(info.matrixtype, 'sparse') && isequal(info.matrixsize, [10 10]) && ...
      isequal(info.sparsecount, 10) && strcmp(info.matrixclass, 'double'));
try
    A = sparse(logical(eye(5)));
    [z, info] = zmat(A);
    ok = isequal(zmat(z, info), A);
catch
    ok = false;
end
known('sparse logical', ok, 'zmat typecasts the nonzero values, which a logical array cannot be');
if (~isoctave)
    skip('diagonal, permutation and range types', 'Octave only');
    return
end
D = {'eye(100)', eye(100); 'diag of a vector', diag([1.5, -2.3, 4.7, 100, 1e-3]); 'single diagonal', single(eye(7)) * 3; ...
     'rectangular diagonal', eye(3, 5)};
for k = 1:size(D, 1)
    if (~strcmp(typeinfo(D{k, 2}), 'diagonal matrix') && isempty(strfind(typeinfo(D{k, 2}), 'diagonal')))
        skip(['diagonal ' D{k, 1}], ['not a diagonal type here: ' typeinfo(D{k, 2})]);
        continue
    end
    [z, info] = zmat(D{k, 2});
    r = zmat(z, info);
    check(['diagonal ' D{k, 1}], strcmp(info.matrixtype, 'diagonal') && isequal(full(r), full(D{k, 2})) && isequal(size(r), size(D{k, 2})));
end
check('eye(1000) is stored as its diagonal', numel(zmat(eye(1000))) < 8000);
[~, ~, P] = lu(magic(6));
if (strcmp(typeinfo(P), 'permutation matrix'))
    [z, info] = zmat(P);
    check('permutation matrix', strcmp(info.matrixtype, 'permutation') && isequal(zmat(z, info), full(P)));
else
    skip('permutation matrix', 'lu() returned a full matrix');
end
R = {'1:1000', 1:1000; '0:0.25:50', 0:0.25:50; '100:-3:1', 100:-3:1; '5:5', 5:5; '-2:0.5:2', -2:0.5:2};
for k = 1:size(R, 1)
    if (~strcmp(typeinfo(R{k, 2}), 'range') && isempty(strfind(typeinfo(R{k, 2}), 'range')))
        skip(['range ' R{k, 1}], 'not a range type here');
        continue
    end
    [z, info] = zmat(R{k, 2});
    r = zmat(z, info);
    check(['range ' R{k, 1}], numel(z) < 64 && isequal(size(r), size(R{k, 2})) && max(abs(r - R{k, 2})) <= 1e-12 * max(1, max(abs(R{k, 2}))));
end
r0 = 1:0;
if (~isempty(strfind(typeinfo(r0), 'range')))
    try
        [z, info] = zmat(r0);
        ok = isempty(zmat(z, info));
    catch
        ok = false;
    end
    known('the empty range 1:0', ok, 'a range is stored as [start step count] from its first element');
end
end

%% -------------------------------------------------------------------------
function group_labelac()
rand('state', 4);
if (~any(strcmp('labelac', methods_available())))
    skip('labelac', 'not in this build');
    return
end
[x, y, z] = ndgrid(1:41, 1:33, 1:27);
seg = uint8((x - 20).^2 + (y - 16).^2 + (z - 13).^2 < 120) + 2 * uint8(x + y > 50);
A = {'3-D uint8', seg; '3-D uint16 x300', uint16(seg) * 300; '3-D int16 negative', int16(seg) - 2; ...
     '3-D int32', int32(seg) * 70000; '3-D uint32', uint32(seg) * 4e9 / 3; '3-D int64 negative', int64(seg) * -2^40; ...
     '3-D uint64', uint64(seg) * 2^60; 'logical', seg > 0; 'char', char(seg + 65); ...
     '2-D', seg(:, :, 10); 'row', reshape(seg(1:500), 1, []); 'column', reshape(seg(1:500), [], 1); ...
     '4-D', reshape(seg(1:41 * 33 * 24), 41, 33, 8, 3); 'scalar', uint8(9); 'one value', 7 * ones(9, 8, 7, 'uint8'); ...
     '4096 labels', uint16(reshape(randperm_(4096) - 1, 64, 64)); 'random int8', int8(floor(rand(30, 20, 10) * 256) - 128); ...
     'double', double(seg) * 1.5; 'single', single(seg) / 3};
for meth = {'labelac', 'slabelac'}
    if (~any(strcmp(meth{1}, methods_available())))
        continue
    end
    for k = 1:size(A, 1)
        a = A{k, 2};
        [zz, info] = zmat(a, 1, meth{1});
        want = a;
        if (ischar(a))
            want = uint8(a);
        end
        check([meth{1} ' ' A{k, 1}], same(zmat(zz, info), want) && isequal(zmat(zz, 0, meth{1}), bytes_of(a)));
    end
end
check('labelac decodes a slabelac stream', ~any(strcmp('slabelac', methods_available())) || ...
      isequal(zmat(zmat(seg, 1, 'slabelac'), 0, 'labelac'), bytes_of(seg)));
% many distinct labels: the contexts keep sparse counts, so time and memory grow with the data
a = uint16(randperm_(16384) - 1);
t = tic;
zz = zmat(a, 1, 'labelac');
te = toc(t);
check('16384 labels round trip', isequal(zmat(zz, 0, 'labelac'), bytes_of(a)));
check(sprintf('16384 distinct labels encode in under 1 s (%.2f s)', te), te < 1);
% wins on segmentations
check('labelac is smaller than zlib -9 and lzma -9 on a segmentation', ...
      numel(zmat(seg, 1, 'labelac')) < numel(zmat(seg, -9, 'zlib')) && numel(zmat(seg, 1, 'labelac')) < numel(zmat(seg, -9, 'lzma')));
% bytes with their element size and shape give the array's stream
v = uint16(seg) * 3;
check('typesize and dims give the array''s own stream', isequal(zmat(bytes_of(v), 1, 'labelac', 'typesize', 2, 'dims', [41 33]), zmat(v, 1, 'labelac')));
check('a vector''s default shape is one row', isequal(zmat(uint8(1:100), 1, 'labelac'), zmat(uint8(1:100)', 1, 'labelac')));
% the same values in a different layout give a different stream (the neighbours are different)
check('the shape changes the stream', ~isequal(zmat(seg, 1, 'labelac'), zmat(permute(seg, [3 2 1]), 1, 'labelac')));
% bad parameters
try
    zmat(uint8(1:12), 1, 'labelac', 'typesize', 3);
    ok = false;
catch
    ok = true;
end
known('labelac rejects typesize 3', ok, 'any typesize is accepted');
try
    zz = zmat(uint8(1:12), 1, 'labelac', 'dims', [5 2]);
    ok = ~isequal(zmat(zz, 0, 'labelac'), uint8(1:12));
catch
    ok = true;
end
known('labelac rejects dims that do not divide the input', ok, 'dims [5 2] for 12 elements are accepted');
end

%% -------------------------------------------------------------------------
function group_large()
rand('state', 9);
y = uint8(floor(rand(1, 9e6).^4 * 256));
[~, info] = zmat(y, 1, 'zlib');
B = info.offsets(2, 2);                % the zlib block size
check(sprintf('zlib blocks of %d bytes', B), B > 0 && B < numel(y));
for n = [B - 1, B, B + 1, 2 * B - 1, 2 * B, 2 * B + 1]
    yy = y(1:n);
    z1 = zmat(yy, 1, 'zlib', 'nthread', 1);
    z8 = zmat(yy, 1, 'zlib', 'nthread', 8);
    [zg, ig] = zmat(yy, 1, 'gzip');
    check(sprintf('%d bytes (%.4f blocks): zlib and gzip', n, n / B), ...
          isequal(z1, z8) && isequal(zmat(z8, 0, 'zlib'), yy) && isequal(zmat(zg, ig), yy));
end
big = reshape(single(sin((1:16e6) / 1e4)), 4000, 4000);      % 64 MB
for m = {'zlib', 'gzip', 'lz4', 'zstd', 'blosc2lz4', 'blosc2zstd', 'lzip', 'xz'}
    if (~any(strcmp(m{1}, methods_available())))
        continue
    end
    if (any(strcmp(m{1}, {'lzip', 'xz'})))
        big = big(:, 1:500);                % (8 MB: the slow encoders)
    end
    [z, info] = zmat(big, 1, m{1});
    check(sprintf('%d MB single array via %s (%.1f MB)', round(numel(big) * 4 / 2^20), m{1}, numel(z) / 2^20), same(zmat(z, info), big));
end
rnd = uint8(floor(rand(1, 16e6) * 256));                     % incompressible
for m = {'zlib', 'lz4', 'zstd', 'blosc2lz4'}
    if (~any(strcmp(m{1}, methods_available())))
        continue
    end
    z = zmat(rnd, 1, m{1});
    check(sprintf('16 MB of random bytes via %s (%.2f%% larger)', m{1}, 100 * (numel(z) / numel(rnd) - 1)), ...
          isequal(zmat(z, 0, m{1}), rnd) && numel(z) < numel(rnd) * 1.01 + 1024);
end
end

%% =========================================================================
%% data
%% =========================================================================

function D = datasets()
% {name, value}: every class, shapes from empty to 5-D, plain and extreme contents
rand('state', 1);
D = {};
shapes = {[0 0], [1 0], [0 5], [1 1], [1 17], [17 1], [7 9], [3 4 5], [2 3 1 4 2]};
classes = {'double', 'single', 'int8', 'uint8', 'int16', 'uint16', 'int32', 'uint32', 'int64', 'uint64', 'logical', 'char'};
for c = 1:numel(classes)
    for s = 1:numel(shapes)
        n = prod(shapes{s});
        v = mod((0:n - 1) * 37 + 11, 120);
        D{end + 1} = {sprintf('%s %s', classes{c}, mat2str(shapes{s})), reshape(cast_(v, classes{c}), [shapes{s} 1 1])};
    end
end
% contents: extremes, special floating-point values, random and constant data
for c = {'int8', 'uint8', 'int16', 'uint16', 'int32', 'uint32', 'int64', 'uint64'}
    D{end + 1} = {[c{1} ' extremes'], [intmin(c{1}), intmax(c{1}), zeros(1, 1, c{1}), ones(1, 1, c{1}), intmax(c{1}) - 1]};
    D{end + 1} = {[c{1} ' random'], cast(floor(rand(1, 3000) * double(intmax(c{1}))), c{1})};
end
D{end + 1} = {'double specials', [NaN, Inf, -Inf, -0, 0, realmin, realmax, eps, realmin / 4, -realmax, pi]};
D{end + 1} = {'single specials', single([NaN, Inf, -Inf, -0, 0, realmin('single'), realmax('single'), eps('single'), realmin('single') / 4])};
D{end + 1} = {'double random', randn(64, 64)};
D{end + 1} = {'single random 3-D', single(randn(20, 15, 10))};
D{end + 1} = {'logical random', rand(50, 40) > 0.6};
D{end + 1} = {'all byte values', uint8(0:255)};
D{end + 1} = {'zeros 100k', zeros(1, 100000, 'uint8')};
D{end + 1} = {'constant 4-D', 3 * ones(10, 10, 10, 10)};
D{end + 1} = {'text', ['zmat ' repmat('round trip text ', 1, 300)]};
D{end + 1} = {'random bytes 50k', uint8(floor(rand(1, 50000) * 256))};
end

function y = cast_(v, cls)
if (strcmp(cls, 'logical'))
    y = mod(v, 2) == 1;
elseif (strcmp(cls, 'char'))
    y = char(mod(v, 90) + 32);
elseif (any(strcmp(cls, {'double', 'single'})))
    y = cast(v - 60.25, cls);
elseif (cls(1) == 'i')
    y = cast(v - 60, cls);
else
    y = cast(v, cls);
end
end

function p = randperm_(n)
[~, p] = sort(rand(1, n));
end

%% =========================================================================
%% helpers
%% =========================================================================

function c = tally(op, verbose)
% the counters: [pass fail known skip]
persistent counts v
if (strcmp(op, 'reset'))
    counts = [0 0 0 0];
    v = verbose;
elseif (strcmp(op, 'verbose'))
    c = v;
    return
elseif (~strcmp(op, 'get'))
    k = find(strcmp(op, {'pass', 'fail', 'known', 'skip'}));
    counts(k) = counts(k) + 1;
end
c = counts;
end

function check(name, ok, detail)
if (ok)
    tally('pass');
    if (tally('verbose'))
        fprintf('   ok      %s\n', name);
    end
else
    tally('fail');
    if (nargin > 2 && ~isempty(detail))
        fprintf('   FAIL    %s: %s\n', name, detail);
    else
        fprintf('   FAIL    %s\n', name);
    end
end
end

function known(name, ok, why)
if (ok)
    tally('pass');
    fprintf('   FIXED   %s (no longer a known failure: %s)\n', name, why);
else
    tally('known');
    fprintf('   KNOWN   %s: %s\n', name, why);
end
end

function skip(name, why)
tally('skip');
fprintf('   skip    %s: %s\n', name, why);
end

function expect_error(name, f, msg)
try
    f();
    check([name ': raises an error'], false, 'no error');
catch err
    check([name ': raises an error'], isempty(msg) || ~isempty(strfind(err.message, msg)), err.message);
end
end

function m = methods_available()
persistent av
if (isempty(av))
    all = {'zlib', 'gzip', 'base64', 'lzip', 'lzma', 'xz', 'lz4', 'lz4hc', 'zstd', 'blosc2blosclz', ...
           'blosc2lz4', 'blosc2lz4hc', 'blosc2zlib', 'blosc2zstd', 'labelac', 'slabelac'};
    av = {};
    for k = 1:numel(all)
        try
            z = zmat(uint8(1:64), 1, all{k});
            if (isequal(zmat(z, 0, all{k}), uint8(1:64)))
                av{end + 1} = all{k};
            end
        catch
        end
    end
end
m = av;
end

function b = bytes_of(x)
% the bytes zmat compresses for x, as a uint8 row
if (islogical(x) || ischar(x))
    b = uint8(reshape(x, 1, []));
elseif (isempty(x))
    b = zeros(1, 0, 'uint8');
else
    b = typecast(reshape(x, 1, []), 'uint8');
end
end

function tf = same(a, b)
% the same class, size and bit pattern (NaN and -0 included)
tf = strcmp(class(a), class(b)) && isequal(size(a), size(b)) && isequal(bytes_of(a), bytes_of(b));
end

function tf = isequaln_(a, b)
tf = isequal(size(a), size(b)) && all((a(:) == b(:)) | (isnan(a(:)) & isnan(b(:))));
end

function z = altered(z)
p = max(1, floor(numel(z) / 2));
z(p) = bitxor(z(p), uint8(85));
end

function s = engine()
if (exist('OCTAVE_VERSION', 'builtin'))
    s = ['Octave ' OCTAVE_VERSION];
else
    s = ['MATLAB ' version];
end
end

function st = shell(cmd)
% a command of the system's, without MATLAB's library paths (they break tools such as Python)
if (~ispc)
    cmd = ['env -u LD_LIBRARY_PATH -u LD_PRELOAD -u DYLD_LIBRARY_PATH ' cmd];
end
st = system(cmd);
end

function tf = has_tool(name)
if (ispc)
    [st, ~] = system(['where ' name ' > NUL 2>&1']);
else
    [st, ~] = system(['command -v ' name ' > /dev/null 2>&1']);
end
tf = (st == 0);
end

function write_bytes(f, b)
fid = fopen(f, 'wb');
fwrite(fid, b, 'uint8');
fclose(fid);
end

function b = read_bytes(f)
fid = fopen(f, 'rb');
if (fid < 0)
    b = [];
    return
end
b = reshape(uint8(fread(fid, inf, 'uint8=>uint8')), 1, []);
fclose(fid);
end

function delete_files(f)
for k = 1:numel(f)
    if (exist(f{k}, 'file'))
        delete(f{k});
    end
end
end

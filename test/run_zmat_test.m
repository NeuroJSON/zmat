function run_zmat_test(tests)
%
% run_zmat_test
%   or
% run_zmat_test(tests)
% run_zmat_test({'c','d','err','special','labelac'})
%
% Unit testing for ZMat toolbox
%
% authors:Qianqian Fang (q.fang <at> neu.edu)
% date: 2022/08/19
%
% input:
%      tests: is a cell array of strings, possible elements include
%         'c':  compression
%         'd':  decompression
%         'err':  error handling
%         'special': special matrix types (sparse, diagonal, permutation, range)
%         'labelac': the labelac and slabelac codecs for label arrays
%
% license:
%     BSD or GPL version 3, see LICENSE_{BSD,GPLv3}.txt files for details
%
% -- this function is part of ZMat toolbox (https://github.com/NeuroJSON/zmat)
%

if (nargin == 0)
    tests = {'c', 'd', 'err', 'special', 'labelac'};
end

%%
if (ismember('c', tests))
    fprintf(sprintf('%s\n', char(ones(1, 79) * 61)));
    fprintf('Test compression\n');
    fprintf(sprintf('%s\n', char(ones(1, 79) * 61)));

    test_zmat('zlib (empty)', 'zlib', [], zeros(1, 0));
    test_zmat('gzip (empty)', 'gzip', '', zeros(1, 0));
    test_zmat('lzma (empty)', 'lzma', zeros(0, 0), zeros(1, 0));
    test_zmat('lzip (empty)', 'lzip', [], zeros(1, 0));
    test_zmat('lz4 (empty)', 'lz4', '', zeros(1, 0));
    test_zmat('lz4hc (empty)', 'lz4hc', zeros(0, 0), zeros(1, 0));
    test_zmat('base64 (empty)', 'base64', [], zeros(1, 0));

    isminiz = zmat('0', 1, 'gzip');
    isminiz = (isminiz(10) == 255);
    if (isminiz)
        test_zmat('zlib (scalar)', 'zlib', pi, [120 156 1 8 0 247 255 24 45 68 84 251 33 9 64 9 224 2 67]);
        test_zmat('gzip (scalar)', 'gzip', 'test gzip', [31 139 8 0 0 0 0 0 0 0 1 9 0 246 255 116 101 115 116 32 103 122 105 112 35 1 18 68 9 0 0 0]);
    else
        test_zmat('zlib (scalar)', 'zlib', pi, [120 156 147 208 117 9 249 173 200 233 0 0 9 224 2 67]);
        test_zmat('gzip (scalar)', 'gzip', 'test gzip', [31 139 8 0 0 0 0 0 0 0 43 73 45 46 81 72 175 202 44 0 0 35 1 18 68 9 0 0 0]);
    end
    test_zmat('lzma (scalar)', 'lzma', uint32(1902), [93 0 0 16 0 4 0 0 0 0 0 0 0 0 55 1 188 0 10 215 98 63 255 251 13 160 0]);
    test_zmat('lzip (scalar)', 'lzip', single(89.8901), [76 90 73 80 0 20 0 93 177 210 100 7 58 15 255 255 252 63 0 0 133 75 237 40 4 0 0 0 0 0 0 0]);
    test_zmat('lz4 (scalar)', 'lz4', 2.71828, [128 144 247 170 149 9 191 5 64]);
    test_zmat('lz4hc (scalar)', 'lz4hc', 0.0, [128 0 0 0 0 0 0 0 0]);
    test_zmat('zstd (scalar)', 'base64', zmat(uint8(198), 1, 'zstd'), 'KLUv/SABCQAAxg==', 'level', 2);
    test_zmat('blosc2blosclz (scalar)', 'base64', zmat(uint8(201), 1, 'blosc2blosclz'), 'BQEHAQEAAAABAAAAIQAAAAAAAAAAAAAAAAAAAAAAAADJ', 'level', 2);
    test_zmat('blosc2lz4 (scalar)', 'base64', zmat(single(202), 1, 'blosc2lz4'), 'BQEHBAQAAAAEAAAAJAAAAAAAAAAAAQEAAAAAAAAAAAAAAEpD', 'level', 2);
    test_zmat('blosc2lz4hc (scalar)', 'base64', zmat(uint32(58392), 1, 'blosc2lz4hc'), 'BQEHBAQAAAAEAAAAJAAAAAAAAAAAAQIAAAAAAAAAAAAY5AAA', 'level', 2);
    if (~isminiz)
        test_zmat('blosc2zlib (scalar)', 'base64', zmat(2.2, 1, 'blosc2zlib'), 'BQEHCAgAAAAIAAAAKAAAAAAAAAAAAQQAAAAAAAAAAACamZmZmZkBQA==', 'level', 2);
    end
    test_zmat('blosc2zstd (scalar)', 'base64', zmat(logical(0.1), 1, 'blosc2zstd'), 'BQEHAQEAAAABAAAAIQAAAAAAAAAAAAUAAAAAAAAAAAAB', 'level', 2);
    test_zmat('base64 (scalar)', 'base64', uint8(100), [90 65 61 61]);

    if (isminiz)
        test_zmat('zlib (array)', 'zlib', uint8([1, 2, 3]), [120 156 1 3 0 252 255 1 2 3 0 13 0 7]);
        test_zmat('gzip (array)', 'gzip', single([pi; exp(1)]), [31 139 8 0 0 0 0 0 0 0 1 8 0 247 255 219 15 73 64 84 248 45 64 197 103 247 17 8 0 0 0]);
    else
        test_zmat('zlib (array)', 'zlib', uint8([1, 2, 3]), [120 156 99 100 98 6 0 0 13 0 7]);
        test_zmat('gzip (array)', 'gzip', single([pi; exp(1)]), [31 139 8 0 0 0 0 0 0 0 187 205 239 233 16 242 67 215 1 0 197 103 247 17 8 0 0 0]);
    end
    test_zmat('lzma (array)', 'lzma', uint8(magic(3)), [93 0 0 16 0 9 0 0 0 0 0 0 0 0 4 0 207 17 232 198 252 139 53 45 235 13 99 255 249 133 192 0]);
    test_zmat('lzip (array)', 'lzip', uint8(reshape(1:(2 * 3 * 4), [3, 2, 4])), [76 90 73 80 0 20 0 0 128 157 97 211 13 93 174 25 62 219 132 40 29 52 41 93 234 35 61 128 60 72 152 87 41 88 255 253 203 224 0 163 16 142 146 24 0 0 0 0 0 0 0]);
    test_zmat('lz4 (array)', 'lz4', [1], [128 0 0 0 0 0 0 240 63]);
    test_zmat('lz4hc (array)', 'lz4hc', 'test zmat', [144 116 101 115 116 32 122 109 97 116]);
    test_zmat('zstd (array)', 'base64', zmat(uint8(magic(5)), 1, 'zstd'), 'KLUv/SAZyQAAERcECgsYBQYMEgEHDRMZCA4UFQIPEBYDCQ==');
    test_zmat('blosc2blosclz (array)', 'base64', zmat(uint8(magic(4)), 1, 'blosc2blosclz'), 'BQEHARAAAAAQAAAAMAAAAAAAAAAAAAAAAAAAAAAAAAAQBQkEAgsHDgMKBg8NCAwB');
    test_zmat('blosc2lz4 (array)', 'base64', zmat(uint16(magic(3)), 1, 'blosc2lz4'), 'BQEHAhIAAAASAAAAMgAAAAAAAAAAAQEAAAAAAAAAAAAIAAMABAABAAUACQAGAAcAAgA=');
    test_zmat('blosc2lz4hc (array)', 'base64', zmat([1.1, 2.1, 3.1], 1, 'blosc2lz4hc'), 'BQEHCBgAAAAYAAAAOAAAAAAAAAAAAQIAAAAAAAAAAACamZmZmZnxP83MzMzMzABAzczMzMzMCEA=');
    if (~isminiz)
        test_zmat('blosc2zlib (array)', 'base64', zmat(uint8(reshape(1:(2 * 3 * 4), [3, 2, 4])), 1, 'blosc2zlib'), 'BQEHARgAAAAYAAAAOAAAAAAAAAAAAAQAAAAAAAAAAAABAgMEBQYHCAkKCwwNDg8QERITFBUWFxg=');
    end
    test_zmat('blosc2zstd (array)', 'base64', zmat(uint8(ones(2, 3, 4)), 1, 'blosc2zstd'), 'BQEHARgAAAAYAAAAOAAAAAAAAAAAAAUAAAAAAAAAAAABAQEBAQEBAQEBAQEBAQEBAQEBAQEBAQE=');
    test_zmat('base64 (array)', 'base64', ['test'; 'zmat'], [100 72 112 108 98 88 78 104 100 72 81 61]);

    if (isminiz)
        test_zmat('zlib (level=9)', 'zlib', 55, [120 218 1 8 0 247 255 0 0 0 0 0 128 75 64 2 94 1 12], 'level', -9);
        test_zmat('zlib (level=2.6)', 'zlib', 55, [120 94 1 8 0 247 255 0 0 0 0 0 128 75 64 2 94 1 12], 'level', -2.6);
        test_zmat('gzip (level)', 'gzip', 'level 9', [31 139 8 0 0 0 0 0 0 0 1 7 0 248 255 108 101 118 101 108 32 57 182 235 101 120 7 0 0 0], 'level', -9);
    else
        test_zmat('zlib (level=9)', 'zlib', 55, [120 218 99 96 0 130 6 111 7 0 2 94 1 12], 'level', -9);
        test_zmat('zlib (level=2.6)', 'zlib', 55, [120 94 99 96 0 130 6 111 7 0 2 94 1 12], 'level', -2.6);
        test_zmat('gzip (level)', 'gzip', 'level 9', [31 139 8 0 0 0 0 0 2 0 203 73 45 75 205 81 176 4 0 182 235 101 120 7 0 0 0], 'level', -9);
    end
    test_zmat('lzma (level)', 'lzma', uint8([1, 2, 3, 4]), [93 0 0 16 0 4 0 0 0 0 0 0 0 0 0 128 157 97 229 167 24 31 255 247 52 128 0], 'level', -9);
    test_zmat('lzip (level)', 'lzip', logical([1, 2, 3, 4]), [76 90 73 80 0 20 0 0 232 190 92 247 255 255 224 0 128 0 153 211 38 246 4 0 0 0 0 0 0 0], 'level', -9);
    test_zmat('lz4 (level)', 'lz4', 'random data', [176 114 97 110 100 111 109 32 100 97 116 97], 'level', -9);
    test_zmat('lz4hc (level)', 'lz4hc', 1.2, [128 51 51 51 51 51 51 243 63], 'level', -9);
    test_zmat('zstd (level=1)', 'base64', zmat(full(eye(10)), -1, 'zstd'), 'KLUv/WAgAp0AAEgAAAAAAADwPwACAL+2UAGZwBE=');
    test_zmat('zstd (level=3)', 'base64', zmat(full(eye(10)), -3, 'zstd'), 'KLUv/WAgAo0AACgAAPA/AAMAv7ZQAQEzLIAF');
    test_zmat('zstd (level=9)', 'base64', zmat(full(eye(10)), -9, 'zstd'), 'KLUv/WAgAo0AACgAAPA/AAMAv7ZQAQEzLIAF');
    test_zmat('zstd (level=19)', 'base64', zmat(full(eye(10)), -19, 'zstd'), 'KLUv/WAgAp0AAEgAAAAAAADwPwACAMW2UAFGwRE=');
    test_zmat('blosc2blosclz (typesize=2)', 'base64', zmat(uint32(magic(4)), 1, 'blosc2blosclz', 'typesize', 2), 'BQEFAkAAAABAAAAATAAAAAAAAAAAAQAAAAAAAAAAAAAkAAAAIAAAABAABQAJAAQAAgALAAcADgADAAoABgAPAA0ACAAMAAEAAAAAAA==');
    test_zmat('blosc2blosclz (typesize=4)', 'base64', zmat(uint32(magic(4)), 1, 'blosc2blosclz', 'typesize', 4), 'BQEXBEAAAABAAAAAYAAAAAAAAAAAAQAAAAAAAAAAAAAQAAAABQAAAAkAAAAEAAAAAgAAAAsAAAAHAAAADgAAAAMAAAAKAAAABgAAAA8AAAANAAAACAAAAAwAAAABAAAA');
    test_zmat('blosc2blosclz (typesize=8)', 'base64', zmat(uint32(magic(4)), 1, 'blosc2blosclz', 'typesize', 8), 'BQEXCEAAAABAAAAAYAAAAAAAAAAAAQAAAAAAAAAAAAAQAAAABQAAAAkAAAAEAAAAAgAAAAsAAAAHAAAADgAAAAMAAAAKAAAABgAAAA8AAAANAAAACAAAAAwAAAABAAAA');
    test_zmat('blosc2zstd (typesize=2)', 'base64', zmat(single(magic(4)), 1, 'blosc2zstd', 'typesize', 2), 'BQGHAkAAAABAAAAAYAAAAAAAAAAAAQUAAAAAAAAAAAAAAIBBAACgQAAAEEEAAIBAAAAAQAAAMEEAAOBAAABgQQAAQEAAACBBAADAQAAAcEEAAFBBAAAAQQAAQEEAAIA/');
    test_zmat('blosc2zstd (typesize=4)', 'base64', zmat(single(magic(4)), 1, 'blosc2zstd', 'typesize', 4), 'BQGVBEAAAABAAAAAVQAAAAAAAAAAAQUAAAAAAAAAAAAkAAAALQAAACi1L/0gQCUBAOAAAICgEIAAMOBgQCDAcFAAQIBBQEFAQEFBQUE/AgByQxMBFg==');
    test_zmat('blosc2zstd (typesize=8)', 'base64', zmat(single(magic(4)), 1, 'blosc2zstd', 'typesize', 8), 'BQGXCEAAAABAAAAAYAAAAAAAAAAAAQUAAAAAAAAAAAAAAIBBAACgQAAAEEEAAIBAAAAAQAAAMEEAAOBAAABgQQAAQEAAACBBAADAQAAAcEEAAFBBAAAAQQAAQEEAAIA/');
    test_zmat('base64 (no newline)', 'base64', uint8(100), sprintf('ZA==\n'), 'level', 3);
    test_zmat('base64 (trailing newline)', 'base64', ones(7, 1), sprintf('AAAAAAAA8D8AAAAAAADwPwAAAAAAAPA/AAAAAAAA8D8AAAAAAADwPwAAAAAAAPA/AAAAAAAA\n8D8='), 'level', 2);
    test_zmat('base64 (all newline)', 'base64', ones(7, 1), sprintf('AAAAAAAA8D8AAAAAAADwPwAAAAAAAPA/AAAAAAAA8D8AAAAAAADwPwAAAAAAAPA/AAAAAAAA\n8D8=\n'), 'level', 3);

    %% xz tests — only available when built with ZMAT_USE_LZMA_SDK
    xz_avail = false;
    try
        zmat(uint8(1), 1, 'xz');
        xz_avail = true;
    catch
    end
    if (xz_avail)
        test_zmat('xz (empty)', 'xz', [], zeros(1, 0));
        test_zmat_roundtrip('xz (scalar)', pi, 0, 'xz');
        test_zmat_roundtrip('xz (uint8 array)', uint8(magic(3)), 0, 'xz');
        test_zmat_roundtrip('xz (float64 array)', rand(100, 1), 0, 'xz');
        test_zmat_roundtrip('xz (string)', uint8('xz compression test'), 0, 'xz');
    else
        fprintf(1, 'SKIP: xz tests (requires ZMAT_USE_LZMA_SDK build)\n');
    end
    %% lzip multi-thread roundtrip — always run; exercises both single-member
    %% (no ZMAT_USE_LZMA_SDK or Windows) and multi-member v1 (other platforms)
    test_zmat_roundtrip('lzip (roundtrip)', uint8(reshape(1:100, [10, 10])), 0, 'lzip');
    test_zmat_roundtrip('lzip (roundtrip, large)', rand(1000, 1), 0, 'lzip');
end
%%
if (ismember('d', tests))
    fprintf(sprintf('%s\n', char(ones(1, 79) * 61)));
    fprintf('Test decompression\n');
    fprintf(sprintf('%s\n', char(ones(1, 79) * 61)));

    test_zmat('zlib (scalar)', 'zlib', uint8([120 156 147 208 117 9 249 173 200 233 0 0 9 224 2 67]), typecast(pi, 'uint8'), 'level', 0);
end
%%
if (ismember('err', tests))
    fprintf(sprintf('%s\n', char(ones(1, 79) * 61)));
    fprintf('Test error messages\n');
    fprintf(sprintf('%s\n', char(ones(1, 79) * 61)));

    test_zmat('empty method', '', [], 'the ''method'' field must be a non-empty string');
    test_zmat('unsupported method', 'ppp', [], 'the specified compression method is not supported');
    test_zmat('unsupported input (cell)', 'zlib', {}, 'input must be a char, non-complex numeric or logical vector or N-D array');
    test_zmat('unsupported input (handle)', 'zlib', @sin, 'input must be a char, non-complex numeric or logical vector or N-D array');
    test_zmat('unsupported input (complex)', 'gzip', 1 + 3i, 'input must be a char, non-complex numeric or logical vector or N-D array');
    try % string() is R2016b or newer; exist('string') is also true in R2016a
        strinput = string(sprintf('zmat\ntest'));
    catch
        strinput = '';
    end
    if (~ischar(strinput))
        test_zmat('unsupported input (string)', 'zlib', strinput, 'input must be a char, non-complex numeric or logical vector or N-D array');
    end
    test_zmat('zlib wrong input format', 'zlib', [1, 2, 3, 4], [], 'level', 0, 'status', -3);
    test_zmat('blosc2zstd wrong input format', 'blosc2zstd', [1, 2, 3, 4], [], 'level', 0, 'status', -11);
    test_zmat('zstd wrong input format', 'zstd', [1, 2, 3, 4], [], 'level', 0, 'status', -9);
    xz_avail_err = false;
    try
        zmat(uint8(1), 1, 'xz');
        xz_avail_err = true;
    catch
    end
    if (xz_avail_err)
        % SZ_ERROR_NO_ARCHIVE = 17 from the LZMA SDK when data has no XZ magic header
        test_zmat('xz wrong input format', 'xz', [1, 2, 3, 4], [], 'level', 0, 'status', 17);
    else
        fprintf(1, 'SKIP: xz error test (requires ZMAT_USE_LZMA_SDK build)\n');
    end
end
%%
if (ismember('special', tests))
    fprintf(sprintf('%s\n', char(ones(1, 79) * 61)));
    fprintf('Test special matrix types\n');
    fprintf(sprintf('%s\n', char(ones(1, 79) * 61)));

    isoctave = exist('OCTAVE_VERSION', 'builtin') ~= 0;
    methods = {'zlib', 'gzip', 'lz4', 'lzma'};

    %% sparse matrix tests (both MATLAB and Octave)

    test_zmat_roundtrip('sparse eye(100)', sparse(eye(100)));
    % seed first: sprand is the only random input in the suite, and unseeded it
    % made the reported compressed size differ from run to run, which shows up
    % as a spurious diff when comparing two runs of the suite
    rand('state', 1);
    test_zmat_roundtrip('sparse sprand(200,150,0.05)', sprand(200, 150, 0.05), 1e-15);
    test_zmat_roundtrip('sparse specific values', sparse([1 2 3 10], [5 6 7 20], [1.5 -2.3 4.7 100], 50, 50));
    test_zmat_roundtrip('sparse column vector', sparse([3; 0; 0; 7; 0; 0; 0; 0; 0; 11]));
    test_zmat_roundtrip('sparse all-zeros', sparse(100, 100));

    % verify info fields for sparse
    [~, info] = zmat(sparse(eye(10)));
    test_zmat_field('sparse info.matrixtype', info, 'matrixtype', 'sparse');
    test_zmat_field('sparse info.matrixsize', info, 'matrixsize', [10 10]);
    test_zmat_field('sparse info.sparsecount', info, 'sparsecount', 10);
    test_zmat_field('sparse info.matrixclass', info, 'matrixclass', 'double');

    % sparse with different compression methods
    for i = 1:length(methods)
        test_zmat_roundtrip(['sparse eye(50) via ' methods{i}], sparse(eye(50)), 0, methods{i});
    end

    %% diagonal matrix tests (Octave only)
    if (isoctave)
        test_zmat_roundtrip('diagonal eye(100)', eye(100));
        test_zmat_roundtrip('diagonal diag([1.5,-2.3,4.7,100,0.001])', diag([1.5, -2.3, 4.7, 100, 0.001]));

        [~, info] = zmat(eye(50));
        test_zmat_field('diagonal info.matrixtype', info, 'matrixtype', 'diagonal');
        test_zmat_field('diagonal info.matrixsize', info, 'matrixsize', [50 50]);
        test_zmat_field('diagonal info.matrixclass', info, 'matrixclass', 'double');

        % compactness: eye(1000) diagonal should compress to tiny size
        ss = zmat(eye(1000));
        if (numel(ss) < 1000 * 1000 * 8 / 100)
            fprintf(1, 'Testing diagonal eye(1000) compact: ok\n\tcompressed size: %d bytes\n', numel(ss));
        else
            warning('Test diagonal eye(1000) compact: failed: compressed size %d is too large', numel(ss));
        end

        for i = 1:length(methods)
            test_zmat_roundtrip(['diagonal eye(50) via ' methods{i}], eye(50), 0, methods{i});
        end

        %% permutation matrix tests (Octave only)
        [~, ~, P] = lu(rand(10));
        if (strcmp(typeinfo(P), 'permutation matrix'))
            test_zmat_roundtrip('permutation from lu(rand(10))', P);

            [~, info] = zmat(P);
            test_zmat_field('permutation info.matrixtype', info, 'matrixtype', 'permutation');
            test_zmat_field('permutation info.matrixsize', info, 'matrixsize', size(P));

            for i = 1:length(methods)
                test_zmat_roundtrip(['permutation via ' methods{i}], P, 0, methods{i});
            end
        else
            fprintf(1, 'SKIP: lu() did not return a permutation matrix type\n');
        end

        %% range tests (Octave only)
        r1 = 1:1000;
        if (strcmp(typeinfo(r1), 'range'))
            test_zmat_roundtrip('range 1:1000', r1);

            [~, info] = zmat(r1);
            test_zmat_field('range info.matrixtype', info, 'matrixtype', 'range');
            test_zmat_field('range info.matrixsize', info, 'matrixsize', [1 1000]);

            % compactness: range should be ~24 bytes (3 doubles) + overhead
            ss = zmat(r1);
            if (numel(ss) < 50)
                fprintf(1, 'Testing range 1:1000 compact: ok\n\tcompressed size: %d bytes\n', numel(ss));
            else
                warning('Test range 1:1000 compact: failed: compressed size %d is too large', numel(ss));
            end

            r2 = 0:0.5:100;
            if (strcmp(typeinfo(r2), 'range'))
                test_zmat_roundtrip('range 0:0.5:100', r2, 1e-12);
            else
                fprintf(1, 'SKIP: 0:0.5:100 is not a range type\n');
            end

            r3 = 100:-1:1;
            if (strcmp(typeinfo(r3), 'range'))
                test_zmat_roundtrip('range 100:-1:1', r3);
            else
                fprintf(1, 'SKIP: 100:-1:1 is not a range type\n');
            end

            for i = 1:length(methods)
                test_zmat_roundtrip(['range 1:500 via ' methods{i}], 1:500, 0, methods{i});
            end
        else
            fprintf(1, 'SKIP: 1:1000 is not a range type in this Octave version\n');
        end
    else
        fprintf(1, 'SKIP: diagonal, permutation, and range tests are Octave only\n');
    end
end

%%
if (ismember('labelac', tests))
    fprintf(sprintf('%s\n', char(ones(1, 79) * 61)));
    fprintf('Test labelac\n');
    fprintf(sprintf('%s\n', char(ones(1, 79) * 61)));

    % the bytes jdai and pyjdata write for the same arrays (memory order: the first dimension fastest)
    test_zmat('labelac (2-D mask)', 'labelac', uint8(magic(6) > 18), [1 1 6 6 36 2 0 1 1 200 255 211 93 57 173 181 220]);
    test_zmat('labelac (uint16 labels)', 'labelac', uint16(magic(4)) * 100, [1 2 4 4 16 16 100 0 200 0 44 1 144 1 244 1 88 2 188 2 32 3 132 3 232 3 76 4 176 4 20 5 120 5 220 5 64 6 1 144 255 11 0 111 166 123 251 85 247 36 166 218 169 181 254 153 86 62 253]);
    test_zmat('labelac (one value)', 'labelac', zeros(3, 4, 'uint8'), [1 1 3 4 12 1 0]);

    % round trips: types, shapes, values that are not small
    [x, y, z] = ndgrid(1:40, 1:32, 1:24);
    seg = uint8((x - 20) .^ 2 + (y - 16) .^ 2 + (z - 12) .^ 2 < 100) + uint8(x > 30) * 2;
    test_zmat_roundtrip('labelac 3-D uint8', seg, 0, 'labelac');
    test_zmat_roundtrip('labelac 3-D logical', seg > 0, 0, 'labelac');
    test_zmat_roundtrip('labelac int32 large values', int32(seg) * 100000 - 7, 0, 'labelac');
    test_zmat_roundtrip('labelac uint64', uint64(seg) * 2^40, 0, 'labelac');
    test_zmat_roundtrip('labelac row vector', uint8(mod(1:1000, 7) > 3), 0, 'labelac');

    % bytes with their element size and shape ('typesize', 'dims') give the array's own stream
    v = uint16(seg) * 3;
    zb = zmat(typecast(v(:)', 'uint8'), 1, 'labelac', 'typesize', 2, 'dims', [40 32]);
    if (isequal(zb, zmat(v, 1, 'labelac')))
        fprintf(1, 'Testing labelac typesize and dims: ok\n');
    else
        warning('Test labelac typesize and dims: failed');
    end

    % slabelac (labelac's version 2): jdai's bytes for a 8x8x4 array with single-label blocks of
    % 0 and of 1, a row of mixed blocks and one element of 2; labelac reads it too
    [x, y, z] = ndgrid(0:7, 0:7, 0:3);
    s = uint8(x >= 4 & y >= 2) + 2 * uint8(z == 3 & x == 0 & y == 0);
    test_zmat('slabelac (blocks)', 'slabelac', s, [2 1 8 8 128 2 3 0 1 2 2 1 170 255 174 46 18 5 192 118 133 178]);
    if (isequal(zmat(zmat(s, 1, 'slabelac'), 0, 'labelac'), s(:)'))
        fprintf(1, 'Testing labelac reading slabelac: ok\n');
    else
        warning('Test labelac reading slabelac: failed');
    end
    test_zmat_roundtrip('slabelac 3-D uint8', seg, 0, 'slabelac');
    test_zmat_roundtrip('slabelac int32 large values', int32(seg) * 100000 - 7, 0, 'slabelac');
    test_zmat_roundtrip('slabelac uint64', uint64(seg) * 2^40, 0, 'slabelac');
    test_zmat_roundtrip('slabelac row vector', uint8(mod(1:1000, 7) > 3), 0, 'slabelac');
end

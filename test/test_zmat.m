function test_zmat(testname, method, input, expected, varargin)
opt = struct('level', 1);

if (length(varargin) > 1 && rem(length(varargin), 2) == 0 && ischar(varargin{1}))
    for i = 1:2:length(varargin)
        opt.(varargin{i}) = varargin{i + 1};
    end
end

try
    [res, info] = zmat(input, opt.level, method);
    if (strcmp(method, 'gzip') && opt.level && length(res) >= 10)
        res(10) = 0;  % the 10th byte of the gzip header is OS ID
    end
catch ME
    if (ischar(expected) && ~isempty(strfind(ME.message, expected)))
        fprintf(1, 'Testing exception %s: ok\n\toutput:''%s''\n', testname, ME.message);
    else
        if (~ischar(expected))
            expected = mat2str(expected);   % (a numeric expectation: the call was not meant to fail)
        end
        warning('Test exception %s: failed: expected ''%s'', obtained ''%s''', testname, expected, ME.message);
    end
    return
end

if (isfield(opt, 'info'))
    res = info.(opt.info);
end

if (isfield(opt, 'status'))
    if (info.status ~= opt.status)
        warning('Test %s: failed: expected ''%s'', obtained ''%s''', testname, tostr(expected), tostr(res));
    else
        fprintf(1, 'Testing %s error: ok\n\tstatus:''%d''\n', testname, info.status);
    end
    return
end

if (~isequal(res, expected))
    warning('Test %s: failed: expected ''%s'', obtained ''%s''', testname, tostr(expected), tostr(res));
else
    if (ischar(res))
        fprintf(1, 'Testing %s: ok\n\toutput:''%s''\n', testname, res);
    else
        fprintf(1, 'Testing %s: ok\n\toutput:''%s''\n', testname, mat2str(res));
    end
    if (isfield(opt, 'info') || opt.level == 0)
        return
    end
    newres = zmat(res, info);
    if (exist('isequaln'))
        try
            if (isequaln(newres, input))
                fprintf(1, '\t%s successfully restored the input\n', method);
            end
        catch
        end
    else
        try
            if (newres == input)
                fprintf(1, '\t%s successfully restored the input\n', method);
            end
        catch
        end
    end
end
end

function s = tostr(x)
if ischar(x)
    s = x;
else
    s = mat2str(x);
end
end
